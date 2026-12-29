/*
 * Copyright (c) 2026 Hey-Muse Workshop contributors.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "hk_weather_net.h"

#include "hk_weather_ca.h"
#include "hk_weather_config.h"
#include "hk_weather_parse.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "muse_wifi.h"

static const char *TAG = "hk_weather_net";

#define NET_TASK_STACK           8192
#define NET_TASK_PRIO            3
#define NET_JOB_QUEUE_LEN        6
#define NET_BODY_CAP             24576
#define NET_HTTP_TIMEOUT_MS      10000
#define NET_REQ_GAP_MS           250
#define NET_RETRY_GAP_MS         250
#define NET_RATE_LIMIT_GAP_MS    750
#define NET_SPEAK_RETRY_MS       200
#define NET_SPEECH_CAP           384

#define TTL_RHRREAD_MS           (60LL * 60 * 1000)
#define TTL_WARNSUM_MS           (60LL * 60 * 1000)
#define TTL_FND_MS               (12LL * 60 * 60 * 1000)
#define FORCE_FND_MIN_AGE_MS     (60LL * 60 * 1000)
#define MANUAL_COOLDOWN_MS       8000LL

#define HKT_OFFSET_SEC           (8 * 3600)
#define SECS_PER_DAY             86400
#define MIN_VALID_YEAR           2025

#define URL_HKO_RHRREAD \
    "https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=rhrread&lang=tc"
#define URL_HKO_WARNSUM \
    "https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=warnsum&lang=tc"
#define URL_HKO_FND \
    "https://data.weather.gov.hk/weatherAPI/opendata/weather.php?dataType=fnd&lang=tc"

typedef enum {
    JOB_REFRESH_IF_STALE = 1,
    JOB_REFRESH_FORCE    = 2,
    JOB_SPEAK            = 3,
} net_job_kind_t;

typedef struct {
    net_job_kind_t kind;
    int8_t district_idx; /* -1 = saved NVS default, 0..17 = override */
    bool ask_sunset_only;
} net_job_t;

static SemaphoreHandle_t s_state_lock;
static QueueHandle_t s_jobs;
static TaskHandle_t s_worker;
static bool (*s_speak_cb)(const char *text);
static void (*s_dirty_cb)(void);

static bool s_has_manual_refresh;
static int64_t s_last_manual_refresh_ms;

/* PSRAM-allocated state and worker scratch buffers.
 * s_http_buf and s_work are owned exclusively by weather_worker_task. */
static hk_weather_snapshot_t *s_snap;
static hk_weather_snapshot_t *s_work;
static char *s_http_buf;
static int64_t s_last_req_ms;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool hkt_from_epoch(time_t utc_sec,
                           uint32_t *yyyymmdd_out,
                           int16_t *min_of_day_out,
                           uint16_t *year_out,
                           uint8_t *month_out,
                           uint8_t *day_out)
{
    if (utc_sec <= 0) {
        return false;
    }
    time_t hkt_sec = utc_sec + (time_t)HKT_OFFSET_SEC;
    struct tm tm_hkt;
    if (!gmtime_r(&hkt_sec, &tm_hkt)) {
        return false;
    }
    int year = tm_hkt.tm_year + 1900;
    int mon = tm_hkt.tm_mon + 1;
    int mday = tm_hkt.tm_mday;
    if (year < MIN_VALID_YEAR ||
        mon < 1 || mon > 12 ||
        mday < 1 || mday > 31 ||
        tm_hkt.tm_hour < 0 || tm_hkt.tm_hour > 23 ||
        tm_hkt.tm_min < 0 || tm_hkt.tm_min > 59) {
        return false;
    }

    if (yyyymmdd_out) {
        *yyyymmdd_out = (uint32_t)year * 10000u + (uint32_t)mon * 100u + (uint32_t)mday;
    }
    if (min_of_day_out) {
        *min_of_day_out = (int16_t)(tm_hkt.tm_hour * 60 + tm_hkt.tm_min);
    }
    if (year_out) {
        *year_out = (uint16_t)year;
    }
    if (month_out) {
        *month_out = (uint8_t)mon;
    }
    if (day_out) {
        *day_out = (uint8_t)mday;
    }
    return true;
}

static void notify_dirty(void)
{
    void (*cb)(void) = NULL;
    if (!s_state_lock) {
        cb = s_dirty_cb;
    } else if (xSemaphoreTake(s_state_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        cb = s_dirty_cb;
        xSemaphoreGive(s_state_lock);
    }
    if (cb) {
        cb();
    }
}

static void pace_requests(void)
{
    int64_t t = now_ms();
    int64_t elapsed = t - s_last_req_ms;
    if (s_last_req_ms > 0 && elapsed >= 0 && elapsed < NET_REQ_GAP_MS) {
        vTaskDelay(pdMS_TO_TICKS((uint32_t)(NET_REQ_GAP_MS - elapsed)));
    }
}

static int http_get_into(const char *url, char *buf, size_t cap, size_t *len_out)
{
    if (len_out) {
        *len_out = 0;
    }
    if (!url || !buf || cap < 2) {
        return -1;
    }
    buf[0] = '\0';

    pace_requests();

    bool use_bundle = false;
    bool retried_open = false;
    bool retried_http = false;

    for (int iter = 0; iter < 3; iter++) {
        esp_http_client_config_t hcfg = {
            .url = url,
            .timeout_ms = NET_HTTP_TIMEOUT_MS,
            .cert_pem = use_bundle ? NULL : HK_WEATHER_HKPOST_ROOT_CA3_PEM,
            .crt_bundle_attach = use_bundle ? esp_crt_bundle_attach : NULL,
            .buffer_size = 2048,
            .buffer_size_tx = 512,
            .keep_alive_enable = false,
        };
        esp_http_client_handle_t client = esp_http_client_init(&hcfg);
        if (!client) {
            s_last_req_ms = now_ms();
            return -1;
        }
        esp_http_client_set_header(client, "User-Agent", "HeyMuse-HK-Weather/1.0");
        esp_http_client_set_header(client, "Accept", "application/json");

        esp_err_t err = esp_http_client_open(client, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "HTTP open failed (iter %d, bundle=%d, %s): %d",
                     iter, use_bundle ? 1 : 0, url, (int)err);
            esp_http_client_cleanup(client);
            s_last_req_ms = now_ms();
            if (!retried_open) {
                retried_open = true;
                use_bundle = true;
                vTaskDelay(pdMS_TO_TICKS(NET_RETRY_GAP_MS));
                continue;
            }
            return -1;
        }

        int64_t hdr_len = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (hdr_len < 0) {
            ESP_LOGW(TAG, "HTTP headers failed (iter %d, bundle=%d, %s)",
                     iter, use_bundle ? 1 : 0, url);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            s_last_req_ms = now_ms();
            if (!retried_http) {
                retried_http = true;
                vTaskDelay(pdMS_TO_TICKS(NET_RETRY_GAP_MS));
                continue;
            }
            return -1;
        }

        size_t total = 0;
        bool overflow = false;
        for (;;) {
            size_t avail = (cap - 1) - total;
            if (avail == 0) {
                char probe = 0;
                int r = esp_http_client_read(client, &probe, 1);
                if (r > 0) {
                    overflow = true;
                    status = -1;
                } else if (r < 0) {
                    status = -1;
                }
                break;
            }
            int r = esp_http_client_read(client, buf + total, (int)avail);
            if (r < 0) {
                status = -1;
                break;
            }
            if (r == 0) {
                break;
            }
            total += (size_t)r;
        }
        buf[total] = '\0';

        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        s_last_req_ms = now_ms();

        if (status == 429 && !retried_http) {
            retried_http = true;
            ESP_LOGW(TAG, "HTTP 429 from %s; retrying once (bundle=%d)",
                     url, use_bundle ? 1 : 0);
            vTaskDelay(pdMS_TO_TICKS(NET_RATE_LIMIT_GAP_MS));
            continue;
        }
        if (overflow) {
            ESP_LOGW(TAG, "HTTP body exceeded %u bytes for %s",
                     (unsigned)(cap - 1), url);
            buf[0] = '\0';
            return -1;
        }
        if (len_out && status == 200) {
            *len_out = total;
        }
        return status;
    }
    return -1;
}

static bool srs_needs_tomorrow(const hk_weather_srs_t *srs,
                               bool tmr_ok,
                               uint32_t today_ymd,
                               int16_t now_min,
                               uint32_t tmr_ymd)
{
    return tmr_ok &&
           srs->valid &&
           srs->yyyymmdd == today_ymd &&
           srs->set_min >= 0 &&
           now_min >= srs->set_min &&
           (!srs->has_next_rise || srs->next_yyyymmdd != tmr_ymd);
}

static void do_refresh(bool force)
{
    if (!muse_wifi_connected()) {
        if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
            s_snap->refreshing = false;
            s_snap->last_net_error = true;
            xSemaphoreGive(s_state_lock);
        }
        notify_dirty();
        return;
    }

    int64_t t_now = now_ms();
    time_t utc_now = time(NULL);

    uint32_t today_ymd = 0;
    uint32_t tmr_ymd = 0;
    int16_t now_min = -1;
    uint16_t t_y = 0, tm_y = 0;
    uint8_t t_m = 0, t_d = 0, tm_m = 0, tm_d = 0;

    bool time_ok = hkt_from_epoch(utc_now, &today_ymd, &now_min, &t_y, &t_m, &t_d);
    bool tmr_ok = time_ok &&
                  hkt_from_epoch(utc_now + (time_t)SECS_PER_DAY,
                                 &tmr_ymd, NULL, &tm_y, &tm_m, &tm_d);

    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        memcpy(s_work, s_snap, sizeof(*s_work));
        xSemaphoreGive(s_state_lock);
    }

    bool need_rhr = force ||
                    !s_work->has_rhrread ||
                    (t_now - s_work->rhrread_fetched_ms) >= TTL_RHRREAD_MS;
    bool need_warn = force ||
                     !s_work->has_warnsum ||
                     (t_now - s_work->warnsum_fetched_ms) >= TTL_WARNSUM_MS;
    bool need_fnd = !s_work->has_fnd ||
                    (t_now - s_work->fnd_fetched_ms) >= TTL_FND_MS ||
                    (force && (t_now - s_work->fnd_fetched_ms) > FORCE_FND_MIN_AGE_MS);
    bool need_srs_today = time_ok &&
                          (!s_work->srs.valid || s_work->srs.yyyymmdd != today_ymd);
    bool need_srs_tmr = srs_needs_tomorrow(&s_work->srs, tmr_ok, today_ymd, now_min, tmr_ymd);

    if (!need_rhr && !need_warn && !need_fnd && !need_srs_today && !need_srs_tmr) {
        bool cleared_err = false;
        if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
            if (s_snap->last_net_error) {
                s_snap->last_net_error = false;
                cleared_err = true;
            }
            xSemaphoreGive(s_state_lock);
        }
        if (cleared_err) {
            notify_dirty();
        }
        return;
    }

    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_snap->refreshing = true;
        xSemaphoreGive(s_state_lock);
    }
    notify_dirty();

    bool any_failed = false;

    if (need_rhr) {
        size_t body_len = 0;
        int code = http_get_into(URL_HKO_RHRREAD, s_http_buf, NET_BODY_CAP, &body_len);
        if (code == 200 && body_len > 0 &&
            hk_weather_parse_rhrread(s_http_buf, body_len, s_work)) {
            int64_t fetched_ms = now_ms();
            s_work->rhrread_fetched_ms = fetched_ms;
            if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
                s_snap->has_rhrread = s_work->has_rhrread;
                s_snap->rhrread_fetched_ms = fetched_ms;
                s_snap->icon = s_work->icon;
                s_snap->has_humidity = s_work->has_humidity;
                s_snap->humidity_pct = s_work->humidity_pct;
                s_snap->has_uv = s_work->has_uv;
                s_snap->uv_index = s_work->uv_index;
                memcpy(s_snap->uv_desc_zh, s_work->uv_desc_zh, sizeof(s_snap->uv_desc_zh));
                memcpy(s_snap->districts, s_work->districts, sizeof(s_snap->districts));
                s_snap->has_hko_temp = s_work->has_hko_temp;
                s_snap->hko_temp_c = s_work->hko_temp_c;
                xSemaphoreGive(s_state_lock);
            }
        } else {
            any_failed = true;
            ESP_LOGW(TAG, "rhrread fetch/parse failed (HTTP %d, %u B)", code, (unsigned)body_len);
        }
    }

    if (need_warn) {
        size_t body_len = 0;
        int code = http_get_into(URL_HKO_WARNSUM, s_http_buf, NET_BODY_CAP, &body_len);
        if (code == 200 && body_len > 0 &&
            hk_weather_parse_warnsum(s_http_buf, body_len, s_work)) {
            int64_t fetched_ms = now_ms();
            s_work->warnsum_fetched_ms = fetched_ms;
            if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
                s_snap->has_warnsum = s_work->has_warnsum;
                s_snap->warnsum_fetched_ms = fetched_ms;
                s_snap->warning_count = s_work->warning_count;
                memcpy(s_snap->warnings, s_work->warnings, sizeof(s_snap->warnings));
                xSemaphoreGive(s_state_lock);
            }
        } else {
            any_failed = true;
            ESP_LOGW(TAG, "warnsum fetch/parse failed (HTTP %d, %u B)", code, (unsigned)body_len);
        }
    }

    if (need_fnd) {
        size_t body_len = 0;
        int code = http_get_into(URL_HKO_FND, s_http_buf, NET_BODY_CAP, &body_len);
        if (code == 200 && body_len > 0 &&
            hk_weather_parse_fnd(s_http_buf, body_len, time_ok ? today_ymd : 0u, s_work)) {
            int64_t fetched_ms = now_ms();
            s_work->fnd_fetched_ms = fetched_ms;
            if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
                s_snap->has_fnd = s_work->has_fnd;
                s_snap->fnd_fetched_ms = fetched_ms;
                s_snap->forecast_count = s_work->forecast_count;
                memcpy(s_snap->forecast, s_work->forecast, sizeof(s_snap->forecast));
                xSemaphoreGive(s_state_lock);
            }
        } else {
            any_failed = true;
            ESP_LOGW(TAG, "fnd fetch/parse failed (HTTP %d, %u B)", code, (unsigned)body_len);
        }
    }

    if (need_srs_today) {
        char url[144];
        snprintf(url, sizeof(url),
                 "https://data.weather.gov.hk/weatherAPI/opendata/opendata.php"
                 "?dataType=SRS&year=%u&month=%u&day=%u&rformat=json",
                 (unsigned)t_y, (unsigned)t_m, (unsigned)t_d);
        size_t body_len = 0;
        int code = http_get_into(url, s_http_buf, NET_BODY_CAP, &body_len);
        if (code == 200 && body_len > 0 &&
            hk_weather_parse_srs(s_http_buf, body_len, false, &s_work->srs)) {
            if (s_work->srs.has_next_rise && s_work->srs.next_yyyymmdd <= s_work->srs.yyyymmdd) {
                s_work->srs.has_next_rise = false;
                s_work->srs.next_yyyymmdd = 0;
                s_work->srs.next_rise_min = -1;
            }
            if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
                s_snap->srs = s_work->srs;
                xSemaphoreGive(s_state_lock);
            }
        } else {
            any_failed = true;
            ESP_LOGW(TAG, "SRS(today) fetch/parse failed (HTTP %d, %u B)", code, (unsigned)body_len);
        }
    }

    if (srs_needs_tomorrow(&s_work->srs, tmr_ok, today_ymd, now_min, tmr_ymd)) {
        char url[144];
        snprintf(url, sizeof(url),
                 "https://data.weather.gov.hk/weatherAPI/opendata/opendata.php"
                 "?dataType=SRS&year=%u&month=%u&day=%u&rformat=json",
                 (unsigned)tm_y, (unsigned)tm_m, (unsigned)tm_d);
        size_t body_len = 0;
        int code = http_get_into(url, s_http_buf, NET_BODY_CAP, &body_len);
        if (code == 200 && body_len > 0 &&
            hk_weather_parse_srs(s_http_buf, body_len, true, &s_work->srs)) {
            if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
                s_snap->srs = s_work->srs;
                xSemaphoreGive(s_state_lock);
            }
        } else {
            any_failed = true;
            ESP_LOGW(TAG, "SRS(tomorrow) fetch/parse failed (HTTP %d, %u B)", code, (unsigned)body_len);
        }
    }

    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_snap->refreshing = false;
        s_snap->last_net_error = any_failed;
        xSemaphoreGive(s_state_lock);
    }
    notify_dirty();
}

static void run_speak_job(int8_t district_idx, bool ask_sunset_only)
{
    (void)ask_sunset_only;

    int64_t t_now = now_ms();
    time_t utc_now = time(NULL);
    uint32_t today_ymd = 0;
    uint32_t tmr_ymd = 0;
    int16_t now_min = -1;
    bool time_ok = hkt_from_epoch(utc_now, &today_ymd, &now_min, NULL, NULL, NULL);
    bool tmr_ok = time_ok &&
                  hkt_from_epoch(utc_now + (time_t)SECS_PER_DAY,
                                 &tmr_ymd, NULL, NULL, NULL, NULL);

    bool need_refresh = false;
    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        bool rhr_stale = !s_snap->has_rhrread ||
                         (t_now - s_snap->rhrread_fetched_ms) >= TTL_RHRREAD_MS;
        bool srs_stale = time_ok &&
                         (!s_snap->srs.valid || s_snap->srs.yyyymmdd != today_ymd);
        bool tmr_stale = srs_needs_tomorrow(&s_snap->srs, tmr_ok, today_ymd, now_min, tmr_ymd);
        need_refresh = rhr_stale || srs_stale || tmr_stale;
        xSemaphoreGive(s_state_lock);
    }

    if (need_refresh && muse_wifi_connected()) {
        do_refresh(false);
    }

    uint8_t dist = (district_idx >= 0 && district_idx < HK_WEATHER_DISTRICT_COUNT)
        ? (uint8_t)district_idx
        : hk_weather_config_get_district();
    if (dist >= HK_WEATHER_DISTRICT_COUNT) {
        dist = HK_WEATHER_DEFAULT_DISTRICT;
    }

    bool (*speak_cb)(const char *text) = NULL;
    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        memcpy(s_work, s_snap, sizeof(*s_work));
        speak_cb = s_speak_cb;
        xSemaphoreGive(s_state_lock);
    }

    if (!speak_cb) {
        return;
    }

    (void)hk_weather_net_get_hkt_now(&today_ymd, &now_min);
    char speech[NET_SPEECH_CAP];
    size_t n = hk_weather_format_speech(s_work, dist, today_ymd, now_min,
                                        speech, sizeof(speech));
    if (n == 0 || speech[0] == '\0') {
        return;
    }

    if (!speak_cb(speech)) {
        /* Previous STT turn may still be tearing down audio; retry once. */
        vTaskDelay(pdMS_TO_TICKS(NET_SPEAK_RETRY_MS));
        if (!speak_cb(speech)) {
            ESP_LOGW(TAG, "speak callback busy after retry");
        }
    }
}

static void weather_worker_task(void *arg)
{
    (void)arg;
    net_job_t job;
    for (;;) {
        if (xQueueReceive(s_jobs, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (job.kind) {
        case JOB_REFRESH_IF_STALE:
            do_refresh(false);
            break;
        case JOB_REFRESH_FORCE:
            do_refresh(true);
            break;
        case JOB_SPEAK:
            run_speak_job(job.district_idx, job.ask_sunset_only);
            break;
        }
    }
}

static void cleanup_init_resources(void)
{
    if (s_http_buf) {
        heap_caps_free(s_http_buf);
        s_http_buf = NULL;
    }
    if (s_work) {
        heap_caps_free(s_work);
        s_work = NULL;
    }
    if (s_snap) {
        heap_caps_free(s_snap);
        s_snap = NULL;
    }
    if (s_jobs) {
        vQueueDelete(s_jobs);
        s_jobs = NULL;
    }
    if (s_state_lock) {
        vSemaphoreDelete(s_state_lock);
        s_state_lock = NULL;
    }
}

esp_err_t hk_weather_net_init(void)
{
    if (s_worker) {
        return ESP_OK;
    }

    s_state_lock = xSemaphoreCreateMutex();
    s_jobs = xQueueCreate(NET_JOB_QUEUE_LEN, sizeof(net_job_t));
    s_snap = (hk_weather_snapshot_t *)heap_caps_malloc(
        sizeof(*s_snap), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_work = (hk_weather_snapshot_t *)heap_caps_malloc(
        sizeof(*s_work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_http_buf = (char *)heap_caps_malloc(
        NET_BODY_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!s_state_lock || !s_jobs || !s_snap || !s_work || !s_http_buf) {
        ESP_LOGE(TAG, "PSRAM allocation failed for hk_weather_net");
        cleanup_init_resources();
        return ESP_ERR_NO_MEM;
    }

    memset(s_snap, 0, sizeof(*s_snap));
    memset(s_work, 0, sizeof(*s_work));
    s_http_buf[0] = '\0';
    s_has_manual_refresh = false;
    s_last_manual_refresh_ms = 0;
    s_last_req_ms = 0;

    BaseType_t ok = xTaskCreateWithCaps(
        weather_worker_task, "hk_weather", NET_TASK_STACK, NULL, NET_TASK_PRIO,
        &s_worker, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create PSRAM weather worker task");
        s_worker = NULL;
        cleanup_init_resources();
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "hk_weather PSRAM worker started");
    return ESP_OK;
}

void hk_weather_net_set_speak_cb(bool (*cb)(const char *text))
{
    if (s_state_lock && xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_speak_cb = cb;
        xSemaphoreGive(s_state_lock);
    } else {
        s_speak_cb = cb;
    }
}

void hk_weather_net_set_dirty_cb(void (*cb)(void))
{
    if (s_state_lock && xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_dirty_cb = cb;
        xSemaphoreGive(s_state_lock);
    } else {
        s_dirty_cb = cb;
    }
}

bool hk_weather_net_request_refresh(bool force)
{
    if (!s_jobs || !s_state_lock) {
        return false;
    }

    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = force ? JOB_REFRESH_FORCE : JOB_REFRESH_IF_STALE;
    job.district_idx = -1;

    if (!force) {
        return xQueueSend(s_jobs, &job, 0) == pdTRUE;
    }

    if (xSemaphoreTake(s_state_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return false;
    }
    int64_t t = now_ms();
    if (s_has_manual_refresh &&
        t >= s_last_manual_refresh_ms &&
        (t - s_last_manual_refresh_ms) < MANUAL_COOLDOWN_MS) {
        xSemaphoreGive(s_state_lock);
        return false;
    }
    bool sent = (xQueueSend(s_jobs, &job, 0) == pdTRUE);
    if (sent) {
        s_has_manual_refresh = true;
        s_last_manual_refresh_ms = t;
    }
    xSemaphoreGive(s_state_lock);
    return sent;
}

bool hk_weather_net_request_speak(int district_idx)
{
    if (!s_jobs) {
        return false;
    }
    if (district_idx < -1 || district_idx >= HK_WEATHER_DISTRICT_COUNT) {
        return false;
    }

    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = JOB_SPEAK;
    job.district_idx = (int8_t)district_idx;
    job.ask_sunset_only = false;
    return xQueueSend(s_jobs, &job, 0) == pdTRUE;
}

bool hk_weather_net_handle_voice_query(const char *heard_utf8)
{
    if (!s_jobs || !heard_utf8 || heard_utf8[0] == '\0') {
        return false;
    }

    hk_weather_voice_query_t q;
    hk_weather_match_voice_query(heard_utf8, &q);
    if (!q.matched) {
        return false;
    }

    int8_t dist = (q.district_idx >= 0 && q.district_idx < HK_WEATHER_DISTRICT_COUNT)
        ? q.district_idx
        : -1;

    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = JOB_SPEAK;
    job.district_idx = dist;
    job.ask_sunset_only = q.ask_sunset_only;
    return xQueueSend(s_jobs, &job, 0) == pdTRUE;
}

void hk_weather_net_get_snapshot(hk_weather_snapshot_t *out, int64_t *now_ms_out)
{
    if (now_ms_out) {
        *now_ms_out = now_ms();
    }
    if (!out) {
        return;
    }
    if (!s_state_lock || !s_snap) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (xSemaphoreTake(s_state_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        memcpy(out, s_snap, sizeof(*out));
        xSemaphoreGive(s_state_lock);
    }
}

bool hk_weather_net_get_hkt_now(uint32_t *yyyymmdd_out, int16_t *min_of_day_out)
{
    if (yyyymmdd_out) {
        *yyyymmdd_out = 0;
    }
    if (min_of_day_out) {
        *min_of_day_out = -1;
    }
    return hkt_from_epoch(time(NULL), yyyymmdd_out, min_of_day_out, NULL, NULL, NULL);
}
