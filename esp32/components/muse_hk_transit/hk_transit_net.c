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

#include "hk_transit_net.h"
#include "hk_transit.h"
#include "hk_transit_ca.h"
#include "hk_transit_config.h"
#include "hk_transit_parse.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static const char *TAG = "hk_transit_net";

#define NET_TASK_STACK      8192
#define NET_TASK_PRIO       3
#define NET_HTTP_TIMEOUT_MS 10000
#define NET_BODY_CAP        24576
#define NET_MAX_ROUTE_STOPS 120
#define NET_STALE_MS        25000
#define NET_RT_SPACE_MS     320

typedef enum {
    JOB_REFRESH_ACTIVE = 1,
    JOB_SPEAK = 2,
    JOB_LOOKUP_DIRS = 3,
    JOB_LOOKUP_STOPS = 4,
} net_job_kind_t;

typedef struct {
    net_job_kind_t kind;
    int slot_idx; /* -1 = active profile, 0..7 = specific slot */
    hk_transit_op_t op;
    char route[HK_TRANSIT_ROUTE_MAX];
    char dir[HK_TRANSIT_DIR_MAX];
    char svc[HK_TRANSIT_SVC_MAX];
    uint16_t page;
} net_job_t;

static SemaphoreHandle_t s_state_lock;
static QueueHandle_t s_jobs;
static TaskHandle_t s_worker;
static bool (*s_speak_cb)(const char *text);

static hk_transit_eta_t s_etas[HK_TRANSIT_TOTAL_SLOTS];
static bool s_refreshing;
static int64_t s_last_ok_ms;
static int64_t s_last_rt_req_ms;

static hk_transit_lookup_dirs_res_t s_dirs_res;
static hk_transit_lookup_stops_res_t s_stops_res;

/* PSRAM-allocated working buffers owned exclusively by the single worker task. */
static char *s_http_buf;
static char (*s_cached_stop_ids)[HK_TRANSIT_STOP_ID_MAX];
static size_t s_cached_stop_count;
static hk_transit_op_t s_cached_op;
static char s_cached_route[HK_TRANSIT_ROUTE_MAX];
static char s_cached_dir[HK_TRANSIT_DIR_MAX];
static char s_cached_svc[HK_TRANSIT_SVC_MAX];

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* Polite pacing for rt.data.gov.hk (prevents HTTP 429 burst throttling). */
static void pace_rt_if_needed(const char *url)
{
    if (!url || !strstr(url, "rt.data.gov.hk")) {
        return;
    }
    int64_t t = now_ms();
    int64_t elapsed = t - s_last_rt_req_ms;
    if (s_last_rt_req_ms > 0 && elapsed >= 0 && elapsed < NET_RT_SPACE_MS) {
        vTaskDelay(pdMS_TO_TICKS((uint32_t)(NET_RT_SPACE_MS - elapsed)));
    }
    s_last_rt_req_ms = now_ms();
}

static int http_get_into(esp_http_client_handle_t existing,
                         const char *url,
                         char *buf,
                         size_t cap)
{
    if (!url || !buf || cap < 2) {
        return -1;
    }
    buf[0] = '\0';

    for (int attempt = 0; attempt < 2; attempt++) {
        pace_rt_if_needed(url);

        esp_http_client_handle_t client = existing;
        bool owned = false;
        if (!client) {
            esp_http_client_config_t hcfg = {
                .url = url,
                .timeout_ms = NET_HTTP_TIMEOUT_MS,
                .cert_pem = (attempt == 0) ? HKPOST_ROOT_CA3_PEM : NULL,
                .crt_bundle_attach = (attempt == 0) ? NULL : esp_crt_bundle_attach,
                .buffer_size = 2048,
                .buffer_size_tx = 512,
                .keep_alive_enable = false,
            };
            client = esp_http_client_init(&hcfg);
            if (!client) {
                return -1;
            }
            owned = true;
            esp_http_client_set_header(client, "User-Agent", "HeyMuse-HK-Transit/1.0");
            esp_http_client_set_header(client, "Accept", "application/json");
        } else {
            esp_http_client_set_url(client, url);
        }

        esp_err_t err = esp_http_client_open(client, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "HTTP open failed (%s): %d", url, (int)err);
            if (owned) {
                esp_http_client_cleanup(client);
            } else {
                esp_http_client_close(client);
            }
            if (attempt == 0) {
                vTaskDelay(pdMS_TO_TICKS(350));
                continue;
            }
            return -1;
        }

        int64_t hdr_len = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        (void)hdr_len;

        size_t total = 0;
        bool overflow = false;
        for (;;) {
            size_t avail = (cap - 1) - total;
            if (avail == 0) {
                /* Drain remaining bytes cleanly if keep-alive so socket stays healthy. */
                char sink[256];
                int r = esp_http_client_read(client, sink, sizeof(sink));
                overflow = true;
                if (r <= 0) {
                    break;
                }
                continue;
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

        if (owned) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
        }

        if (status == 429 && attempt == 0) {
            ESP_LOGW(TAG, "HTTP 429 from %s; retrying once after 750ms", url);
            vTaskDelay(pdMS_TO_TICKS(750));
            continue;
        }
        if (overflow) {
            ESP_LOGW(TAG, "HTTP body truncated at %u bytes for %s", (unsigned)total, url);
        }
        return status;
    }
    return -1;
}

static bool fetch_slot_eta(const hk_transit_slot_t *slot, hk_transit_eta_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!slot || slot->op == HK_OP_EMPTY) {
        out->status = HK_ETA_IDLE;
        return true;
    }
    if (!muse_wifi_connected()) {
        out->status = HK_ETA_ERROR;
        copy_str(out->remark, sizeof(out->remark), "未連 Wi-Fi");
        return false;
    }

    char url[192];
    if (slot->op == HK_OP_KMB) {
        const char *svc = slot->service_type[0] ? slot->service_type : "1";
        snprintf(url, sizeof(url),
                 "https://data.etabus.gov.hk/v1/transport/kmb/eta/%s/%s/%s",
                 slot->stop_id, slot->route, svc);
    } else if (slot->op == HK_OP_CTB) {
        snprintf(url, sizeof(url),
                 "https://rt.data.gov.hk/v2/transport/citybus/eta/CTB/%s/%s",
                 slot->stop_id, slot->route);
    } else if (slot->op == HK_OP_MTR) {
        snprintf(url, sizeof(url),
                 "https://rt.data.gov.hk/v1/transport/mtr/getSchedule.php?line=%s&sta=%s&lang=TC",
                 slot->route, slot->stop_id);
    } else {
        out->status = HK_ETA_IDLE;
        return false;
    }

    int code = http_get_into(NULL, url, s_http_buf, NET_BODY_CAP);
    if (code != 200) {
        out->status = HK_ETA_ERROR;
        if (code == 429) {
            copy_str(out->remark, sizeof(out->remark), "查詢過密，請稍候");
        } else {
            copy_str(out->remark, sizeof(out->remark), "連線失敗");
        }
        return false;
    }

    bool ok = false;
    if (slot->op == HK_OP_KMB) {
        ok = hk_transit_parse_kmb_eta(s_http_buf, slot, out);
    } else if (slot->op == HK_OP_CTB) {
        ok = hk_transit_parse_ctb_eta(s_http_buf, slot, out);
    } else if (slot->op == HK_OP_MTR) {
        ok = hk_transit_parse_mtr_eta(s_http_buf, slot, out);
    }
    out->updated_ms = now_ms();
    return ok;
}

static void run_refresh_profile(uint8_t profile)
{
    hk_transit_cfg_t cfg;
    hk_transit_config_get(&cfg);
    if (profile >= HK_TRANSIT_PROFILES) {
        profile = 0;
    }
    int base = (int)profile * HK_TRANSIT_SLOTS_PER_PROF;

    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_refreshing = true;
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            if (cfg.slots[base + i].op != HK_OP_EMPTY &&
                s_etas[base + i].status == HK_ETA_IDLE) {
                s_etas[base + i].status = HK_ETA_LOADING;
            }
        }
        xSemaphoreGive(s_state_lock);
    }
    hk_transit_ui_mark_dirty();

    bool any_ok = false;
    for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
        hk_transit_eta_t res;
        bool ok = fetch_slot_eta(&cfg.slots[base + i], &res);
        if (ok && cfg.slots[base + i].op != HK_OP_EMPTY) {
            any_ok = true;
        }
        if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
            s_etas[base + i] = res;
            xSemaphoreGive(s_state_lock);
        }
        hk_transit_ui_mark_dirty();
    }

    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_refreshing = false;
        if (any_ok) {
            s_last_ok_ms = now_ms();
        }
        xSemaphoreGive(s_state_lock);
    }
    hk_transit_ui_mark_dirty();
}

static void run_speak_job(int global_slot_idx)
{
    hk_transit_cfg_t cfg;
    hk_transit_config_get(&cfg);

    uint8_t prof = cfg.active_profile;
    int single_in_prof = -1;
    if (global_slot_idx >= 0 && global_slot_idx < HK_TRANSIT_TOTAL_SLOTS) {
        prof = (uint8_t)(global_slot_idx / HK_TRANSIT_SLOTS_PER_PROF);
        single_in_prof = global_slot_idx % HK_TRANSIT_SLOTS_PER_PROF;
    }
    int base = (int)prof * HK_TRANSIT_SLOTS_PER_PROF;
    int64_t t = now_ms();

    /* Refresh stale or uncached target slot(s) first so spoken ETAs are live. */
    if (single_in_prof >= 0) {
        hk_transit_eta_t cur = {0};
        if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
            cur = s_etas[base + single_in_prof];
            xSemaphoreGive(s_state_lock);
        }
        if (cur.status != HK_ETA_OK || (t - cur.updated_ms) > NET_STALE_MS) {
            hk_transit_eta_t fresh;
            fetch_slot_eta(&cfg.slots[base + single_in_prof], &fresh);
            if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
                s_etas[base + single_in_prof] = fresh;
                if (fresh.status == HK_ETA_OK) {
                    s_last_ok_ms = now_ms();
                }
                xSemaphoreGive(s_state_lock);
            }
            hk_transit_ui_mark_dirty();
        }
    } else {
        bool need_refresh = false;
        if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
            for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
                if (cfg.slots[base + i].op != HK_OP_EMPTY &&
                    (s_etas[base + i].status == HK_ETA_IDLE ||
                     (t - s_etas[base + i].updated_ms) > NET_STALE_MS)) {
                    need_refresh = true;
                    break;
                }
            }
            xSemaphoreGive(s_state_lock);
        }
        if (need_refresh) {
            run_refresh_profile(prof);
        }
    }

    hk_transit_eta_t prof_etas[HK_TRANSIT_SLOTS_PER_PROF] = {0};
    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        memcpy(prof_etas, &s_etas[base], sizeof(prof_etas));
        xSemaphoreGive(s_state_lock);
    }

    char speech[HK_TRANSIT_SPEECH_MAX];
    hk_transit_format_speech(&cfg.slots[base], prof_etas, single_in_prof, speech, sizeof(speech));
    if (s_speak_cb && speech[0]) {
        if (!s_speak_cb(speech)) {
            ESP_LOGW(TAG, "speak callback returned busy/not ready");
        }
    }
}

static void run_lookup_dirs(const net_job_t *job)
{
    hk_transit_lookup_dirs_res_t res;
    memset(&res, 0, sizeof(res));
    res.op = job->op;
    copy_str(res.route, sizeof(res.route), job->route);

    if (!muse_wifi_connected()) {
        copy_str(res.error, sizeof(res.error), "未連 Wi-Fi");
    } else if (job->op == HK_OP_KMB) {
        char url[160];
        hk_transit_dir_info_t d_o, d_i;
        memset(&d_o, 0, sizeof(d_o));
        memset(&d_i, 0, sizeof(d_i));

        static const char *const KMB_SVCS[] = {"1", "2"};
        for (size_t si = 0; si < 2 && res.dir_count == 0; si++) {
            snprintf(url, sizeof(url),
                     "https://data.etabus.gov.hk/v1/transport/kmb/route/%s/outbound/%s",
                     job->route, KMB_SVCS[si]);
            if (http_get_into(NULL, url, s_http_buf, NET_BODY_CAP) == 200 &&
                hk_transit_parse_kmb_route_dir(s_http_buf, &d_o)) {
                res.dirs[res.dir_count++] = d_o;
            }
            snprintf(url, sizeof(url),
                     "https://data.etabus.gov.hk/v1/transport/kmb/route/%s/inbound/%s",
                     job->route, KMB_SVCS[si]);
            if (http_get_into(NULL, url, s_http_buf, NET_BODY_CAP) == 200 &&
                hk_transit_parse_kmb_route_dir(s_http_buf, &d_i)) {
                res.dirs[res.dir_count++] = d_i;
            }
        }
        if (res.dir_count > 0) {
            res.ok = true;
        } else {
            copy_str(res.error, sizeof(res.error), "搵唔到呢條九巴路線");
        }
    } else if (job->op == HK_OP_CTB) {
        char url[160];
        snprintf(url, sizeof(url),
                 "https://rt.data.gov.hk/v2/transport/citybus/route/CTB/%s",
                 job->route);
        hk_transit_dir_info_t d_o, d_i;
        if (http_get_into(NULL, url, s_http_buf, NET_BODY_CAP) == 200 &&
            hk_transit_parse_ctb_route_info(s_http_buf, &d_o, &d_i)) {
            res.dirs[0] = d_o;
            res.dirs[1] = d_i;
            res.dir_count = 2;
            res.ok = true;
        } else {
            copy_str(res.error, sizeof(res.error), "搵唔到呢條城巴路線");
        }
    }

    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_dirs_res = res;
        xSemaphoreGive(s_state_lock);
    }
    hk_transit_ui_mark_dirty();
}

static void run_lookup_stops(const net_job_t *job)
{
    hk_transit_lookup_stops_res_t res;
    memset(&res, 0, sizeof(res));
    res.page = job->page;

    if (!muse_wifi_connected()) {
        copy_str(res.error, sizeof(res.error), "未連 Wi-Fi");
        goto done;
    }

    const char *svc = job->svc[0] ? job->svc : "1";
    bool cache_hit = (s_cached_stop_count > 0 &&
                      s_cached_op == job->op &&
                      strcmp(s_cached_route, job->route) == 0 &&
                      strcmp(s_cached_dir, job->dir) == 0 &&
                      strcmp(s_cached_svc, svc) == 0);

    if (!cache_hit) {
        char url[192];
        const char *dir_word = (strcmp(job->dir, "I") == 0) ? "inbound" : "outbound";
        if (job->op == HK_OP_KMB) {
            snprintf(url, sizeof(url),
                     "https://data.etabus.gov.hk/v1/transport/kmb/route-stop/%s/%s/%s",
                     job->route, dir_word, svc);
        } else {
            snprintf(url, sizeof(url),
                     "https://rt.data.gov.hk/v2/transport/citybus/route-stop/CTB/%s/%s",
                     job->route, dir_word);
        }
        int code = http_get_into(NULL, url, s_http_buf, NET_BODY_CAP);
        if (code != 200) {
            copy_str(res.error, sizeof(res.error), "載入車站表失敗");
            goto done;
        }
        s_cached_stop_count = hk_transit_parse_route_stops(s_http_buf, s_cached_stop_ids, NET_MAX_ROUTE_STOPS);
        if (s_cached_stop_count == 0) {
            copy_str(res.error, sizeof(res.error), "呢個方向無車站");
            goto done;
        }
        s_cached_op = job->op;
        copy_str(s_cached_route, sizeof(s_cached_route), job->route);
        copy_str(s_cached_dir, sizeof(s_cached_dir), job->dir);
        copy_str(s_cached_svc, sizeof(s_cached_svc), svc);
    }

    res.total_stops = (uint16_t)s_cached_stop_count;
    size_t start = (size_t)job->page * HK_TRANSIT_PAGE_STOPS;
    if (start >= s_cached_stop_count) {
        start = 0;
        res.page = 0;
    }
    size_t end = start + HK_TRANSIT_PAGE_STOPS;
    if (end > s_cached_stop_count) {
        end = s_cached_stop_count;
    }

    /* Reuse one Keep-Alive HTTPS session across the 5 stops on this page. */
    char first_url[192];
    if (job->op == HK_OP_KMB) {
        snprintf(first_url, sizeof(first_url),
                 "https://data.etabus.gov.hk/v1/transport/kmb/stop/%s",
                 s_cached_stop_ids[start]);
    } else {
        snprintf(first_url, sizeof(first_url),
                 "https://rt.data.gov.hk/v2/transport/citybus/stop/%s",
                 s_cached_stop_ids[start]);
    }

    esp_http_client_config_t hcfg = {
        .url = first_url,
        .timeout_ms = NET_HTTP_TIMEOUT_MS,
        .cert_pem = HKPOST_ROOT_CA3_PEM,
        .buffer_size = 2048,
        .buffer_size_tx = 512,
        .keep_alive_enable = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (client) {
        esp_http_client_set_header(client, "User-Agent", "HeyMuse-HK-Transit/1.0");
        esp_http_client_set_header(client, "Connection", "keep-alive");
    }

    for (size_t i = start; i < end && res.count < HK_TRANSIT_PAGE_STOPS; i++) {
        char url[192];
        if (job->op == HK_OP_KMB) {
            snprintf(url, sizeof(url),
                     "https://data.etabus.gov.hk/v1/transport/kmb/stop/%s",
                     s_cached_stop_ids[i]);
        } else {
            snprintf(url, sizeof(url),
                     "https://rt.data.gov.hk/v2/transport/citybus/stop/%s",
                     s_cached_stop_ids[i]);
        }
        hk_transit_stop_item_t *it = &res.items[res.count];
        copy_str(it->stop_id, sizeof(it->stop_id), s_cached_stop_ids[i]);
        if (http_get_into(client, url, s_http_buf, NET_BODY_CAP) == 200 &&
            hk_transit_parse_stop_name(s_http_buf, it->name_tc, sizeof(it->name_tc))) {
            /* parsed name_tc */
        } else {
            snprintf(it->name_tc, sizeof(it->name_tc), "車站 #%u", (unsigned)(i + 1));
        }
        res.count++;
    }

    if (client) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    res.ok = (res.count > 0);

done:
    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        s_stops_res = res;
        xSemaphoreGive(s_state_lock);
    }
    hk_transit_ui_mark_dirty();
}

static void transit_worker_task(void *arg)
{
    (void)arg;
    net_job_t job;
    for (;;) {
        if (xQueueReceive(s_jobs, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (job.kind) {
        case JOB_REFRESH_ACTIVE:
            run_refresh_profile(hk_transit_config_get_profile());
            break;
        case JOB_SPEAK:
            run_speak_job(job.slot_idx);
            break;
        case JOB_LOOKUP_DIRS:
            run_lookup_dirs(&job);
            break;
        case JOB_LOOKUP_STOPS:
            run_lookup_stops(&job);
            break;
        }
    }
}

esp_err_t hk_transit_net_init(void)
{
    if (s_worker) {
        return ESP_OK;
    }
    s_state_lock = xSemaphoreCreateMutex();
    s_jobs = xQueueCreate(8, sizeof(net_job_t));
    s_http_buf = (char *)heap_caps_malloc(NET_BODY_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_cached_stop_ids = (char (*)[HK_TRANSIT_STOP_ID_MAX])heap_caps_malloc(
        NET_MAX_ROUTE_STOPS * HK_TRANSIT_STOP_ID_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!s_state_lock || !s_jobs || !s_http_buf || !s_cached_stop_ids) {
        ESP_LOGE(TAG, "PSRAM allocation failed for hk_transit_net");
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = xTaskCreateWithCaps(
        transit_worker_task, "hk_transit", NET_TASK_STACK, NULL, NET_TASK_PRIO,
        &s_worker, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create PSRAM transit worker task");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "hk_transit PSRAM worker started");
    return ESP_OK;
}

void hk_transit_net_set_speak_cb(bool (*cb)(const char *text))
{
    s_speak_cb = cb;
}

void hk_transit_net_get_snapshot(hk_transit_eta_t out[HK_TRANSIT_TOTAL_SLOTS],
                                 bool *refreshing_out,
                                 int64_t *last_ok_ms_out)
{
    if (s_state_lock && xSemaphoreTake(s_state_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (out) {
            memcpy(out, s_etas, sizeof(s_etas));
        }
        if (refreshing_out) {
            *refreshing_out = s_refreshing;
        }
        if (last_ok_ms_out) {
            *last_ok_ms_out = s_last_ok_ms;
        }
        xSemaphoreGive(s_state_lock);
    }
}

void hk_transit_net_request_refresh(void)
{
    if (!s_jobs) {
        return;
    }
    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = JOB_REFRESH_ACTIVE;
    (void)xQueueSend(s_jobs, &job, 0);
}

bool hk_transit_net_request_speak(int global_slot_idx)
{
    if (!s_jobs) {
        return false;
    }
    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = JOB_SPEAK;
    job.slot_idx = global_slot_idx;
    return xQueueSend(s_jobs, &job, 0) == pdTRUE;
}

bool hk_transit_net_handle_voice_query(const char *heard_utf8)
{
    if (!heard_utf8 || !heard_utf8[0]) {
        return false;
    }
    hk_transit_cfg_t cfg;
    hk_transit_config_get(&cfg);
    hk_voice_query_t q;
    hk_transit_match_voice_query(heard_utf8, &cfg, &q);
    if (q.kind == HK_VOICE_Q_SWITCH_PROFILE) {
        (void)hk_transit_config_set_profile(q.target_profile);
        hk_transit_ui_mark_dirty();
        return hk_transit_net_request_speak(-1);
    }
    if (q.kind == HK_VOICE_Q_SPEAK_SLOT && q.slot_idx >= 0) {
        uint8_t prof = (uint8_t)(q.slot_idx / HK_TRANSIT_SLOTS_PER_PROF);
        if (prof != cfg.active_profile) {
            (void)hk_transit_config_set_profile(prof);
            hk_transit_ui_mark_dirty();
        }
        return hk_transit_net_request_speak(q.slot_idx);
    }
    return hk_transit_net_request_speak(-1);
}

bool hk_transit_net_lookup_bus_dirs(hk_transit_op_t op, const char *route)
{
    if (!s_jobs || !route || !route[0]) {
        return false;
    }
    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        memset(&s_dirs_res, 0, sizeof(s_dirs_res));
        s_dirs_res.busy = true;
        s_dirs_res.op = op;
        copy_str(s_dirs_res.route, sizeof(s_dirs_res.route), route);
        xSemaphoreGive(s_state_lock);
    }
    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = JOB_LOOKUP_DIRS;
    job.op = op;
    copy_str(job.route, sizeof(job.route), route);
    hk_transit_ui_mark_dirty();
    return xQueueSend(s_jobs, &job, 0) == pdTRUE;
}

void hk_transit_net_get_bus_dirs(hk_transit_lookup_dirs_res_t *out)
{
    if (!out || !s_state_lock) {
        return;
    }
    if (xSemaphoreTake(s_state_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        *out = s_dirs_res;
        xSemaphoreGive(s_state_lock);
    }
}

bool hk_transit_net_lookup_bus_stops(hk_transit_op_t op,
                                     const char *route,
                                     const char *dir,
                                     const char *service_type,
                                     uint16_t page)
{
    if (!s_jobs || !route || !route[0] || !dir || !dir[0]) {
        return false;
    }
    if (xSemaphoreTake(s_state_lock, portMAX_DELAY) == pdTRUE) {
        memset(&s_stops_res, 0, sizeof(s_stops_res));
        s_stops_res.busy = true;
        s_stops_res.page = page;
        xSemaphoreGive(s_state_lock);
    }
    net_job_t job;
    memset(&job, 0, sizeof(job));
    job.kind = JOB_LOOKUP_STOPS;
    job.op = op;
    copy_str(job.route, sizeof(job.route), route);
    copy_str(job.dir, sizeof(job.dir), dir);
    copy_str(job.svc, sizeof(job.svc), service_type ? service_type : "");
    job.page = page;
    hk_transit_ui_mark_dirty();
    return xQueueSend(s_jobs, &job, 0) == pdTRUE;
}

void hk_transit_net_get_bus_stops(hk_transit_lookup_stops_res_t *out)
{
    if (!out || !s_state_lock) {
        return;
    }
    if (xSemaphoreTake(s_state_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        *out = s_stops_res;
        xSemaphoreGive(s_state_lock);
    }
}
