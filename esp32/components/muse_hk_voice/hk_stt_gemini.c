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

#include "hk_stt_gemini.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "hk_stt_format.h"
#include "hk_voice_config.h"
#include "hk_voice_presets.h"

#ifndef HK_HOST_TEST
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "hk_stt";
#endif

#define HK_STT_TASK_STACK      10240
#define HK_STT_TASK_PRIORITY   3
#define HK_STT_HTTP_TIMEOUT_MS 5000
#define HK_STT_DEADLINE_US     15000000LL
#define HK_STT_WAV_BUF_BYTES   (HK_STT_WAV_HEADER_BYTES + HK_STT_MAX_PCM_BYTES)
#define HK_STT_URL_MAX         (HK_URL_MAX + 1U)
#define HK_STT_AUTH_HDR_MAX    (HK_KEY_MAX + 16U)

#ifndef HK_HOST_TEST
static const char HK_STT_JSON_PREFIX[] =
    "{\"contents\":[{\"parts\":[{\"text\":\""
    "請將呢段語音精準轉錄為香港繁體中文（廣東話口語可保留自然粵語用字，中英夾雜保留英文詞彙）。"
    "只輸出轉錄文字，唔好加任何解釋或標點以外嘅前綴。"
    "\"},{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"";
static const char HK_STT_JSON_SUFFIX[] =
    "\"}}]}]}";
static const char HK_STT_LOCAL_CHAT_MID[] =
    ",\"temperature\":0,\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\""
    "請將呢段語音精準轉錄為香港繁體中文（廣東話口語可保留自然粵語用字，中英夾雜保留英文詞彙）。"
    "只輸出轉錄文字，唔好加任何解釋或標點以外嘅前綴。"
    "\"},{\"type\":\"input_audio\",\"input_audio\":{\"format\":\"wav\",\"data\":\"";
static const char HK_STT_LOCAL_CHAT_SUFFIX[] =
    "\"}}]}]}";
static const char HK_STT_MP_BOUNDARY[] = "----MuseHKSttBoundary7e9a";
#endif

/* Packed (gen << 3) | (muse_stt_state_t & 7U).
 * 5 states require 3 bits, leaving 29 bits for monotonic generation IDs. */
static _Atomic uint32_t s_gen_state = 0;

static uint8_t *s_wav_buf = NULL;
static char *s_text_buf = NULL;
static char *s_parsed_buf = NULL;
static size_t s_pcm_bytes = 0;
static uint32_t s_rec_gen = 0;
static size_t s_text_len = 0;
static uint32_t s_text_gen = 0;

#ifndef HK_HOST_TEST
static SemaphoreHandle_t s_lock = NULL;
static TaskHandle_t s_worker = NULL;
static uint32_t s_req_gen_slot = 0;
static size_t s_req_wav_len = 0;
static char *s_resp_buf = NULL;
static char *s_b64_chunk = NULL;
static hk_voice_cfg_t *s_work_cfg = NULL;
static char *s_url_buf = NULL;
static char *s_key_hdr = NULL;
#else
static uint32_t s_host_last_gen = 0;
static size_t s_host_last_wav_len = 0;
static unsigned s_host_dispatch_count = 0;
#endif

static uint32_t pack_gs(uint32_t gen, muse_stt_state_t st)
{
    return (gen << 3) | ((uint32_t)st & 7U);
}

static uint32_t gs_gen(uint32_t gs)
{
    return gs >> 3;
}

static muse_stt_state_t gs_state(uint32_t gs)
{
    return (muse_stt_state_t)(gs & 7U);
}

static uint32_t next_gen(uint32_t cur)
{
    uint32_t g = (cur + 1U) & 0x1FFFFFFFU;
    return g == 0 ? 1U : g;
}

#ifndef HK_HOST_TEST
static bool is_current_gen(uint32_t gen)
{
    return gs_gen(atomic_load_explicit(&s_gen_state, memory_order_acquire)) == gen;
}
#endif

static bool set_state_if_gen(uint32_t my_gen, muse_stt_state_t new_st)
{
    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    while (gs_gen(cur) == my_gen) {
        uint32_t next = pack_gs(my_gen, new_st);
        if (atomic_compare_exchange_strong_explicit(&s_gen_state, &cur, next,
                                                    memory_order_release,
                                                    memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

static void secure_zero(void *p, size_t n)
{
    volatile unsigned char *vp = (volatile unsigned char *)p;
    while (n--) {
        *vp++ = 0;
    }
}

static void *hk_psram_alloc(size_t n)
{
#ifndef HK_HOST_TEST
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n);
#endif
}

static void hk_psram_free(void *p)
{
    if (!p) {
        return;
    }
#ifndef HK_HOST_TEST
    heap_caps_free(p);
#else
    free(p);
#endif
}

static void lock_take(void)
{
#ifndef HK_HOST_TEST
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
#endif
}

static void lock_give(void)
{
#ifndef HK_HOST_TEST
    (void)xSemaphoreGive(s_lock);
#endif
}

static bool cfg_ready_for_stt(const hk_voice_cfg_t *cfg)
{
    if (!cfg) {
        return false;
    }
    if (cfg->stt_mode == HK_STT_GEMINI) {
        if (cfg->stt_key[0] == '\0') {
            return false;
        }
        const char *model = cfg->stt_model[0] ? cfg->stt_model : HK_STT_DEFAULT_MODEL;
        char url_tmp[HK_STT_URL_MAX];
        return hk_stt_build_gemini_url(model, url_tmp, sizeof(url_tmp));
    }
    if (cfg->stt_mode == HK_STT_LOCAL) {
        return cfg->stt_url[0] != '\0' && hk_voice_url_allowed(cfg->stt_url);
    }
    return false;
}

static bool publish_text_if_gen(uint32_t my_gen, const char *text)
{
    if (!text || text[0] == '\0' || !s_text_buf) {
        return false;
    }
    size_t len = strlen(text);
    if (len >= HK_STT_TEXT_BUF_BYTES) {
        return false;
    }

    bool published = false;
    lock_take();
    uint32_t expected = pack_gs(my_gen, MUSE_STT_RUNNING);
    if (atomic_load_explicit(&s_gen_state, memory_order_acquire) == expected) {
        memcpy(s_text_buf, text, len + 1U);
        s_text_len = len;
        s_text_gen = my_gen;
        if (atomic_compare_exchange_strong_explicit(&s_gen_state, &expected,
                                                    pack_gs(my_gen, MUSE_STT_DONE),
                                                    memory_order_release,
                                                    memory_order_acquire)) {
            published = true;
        } else {
            secure_zero(s_text_buf, len + 1U);
            s_text_len = 0;
            s_text_gen = 0;
        }
    }
    lock_give();
    return published;
}

#ifndef HK_HOST_TEST
static bool deadline_expired(int64_t deadline_us)
{
    return esp_timer_get_time() >= deadline_us;
}

static bool http_write_all(esp_http_client_handle_t client,
                           uint32_t my_gen,
                           int64_t deadline_us,
                           const char *data,
                           size_t len,
                           bool *cancelled)
{
    size_t sent = 0;
    while (sent < len) {
        if (!is_current_gen(my_gen)) {
            if (cancelled) {
                *cancelled = true;
            }
            return false;
        }
        if (deadline_expired(deadline_us)) {
            ESP_LOGW(TAG, "STT deadline exceeded during write");
            return false;
        }
        int w = esp_http_client_write(client, data + sent, (int)(len - sent));
        if (w <= 0) {
            ESP_LOGW(TAG, "STT write failed: %d", w);
            return false;
        }
        sent += (size_t)w;
    }
    return true;
}

static bool perform_stt_http(uint32_t my_gen, const hk_voice_cfg_t *cfg, size_t wav_len)
{
    esp_http_client_handle_t client = NULL;
    char *dyn_prefix = NULL;
    char *dyn_suffix = NULL;
    bool opened = false;
    bool cancelled = false;
    bool ok = false;

    const bool is_local = (cfg->stt_mode == HK_STT_LOCAL);
    const bool local_chat = is_local && hk_stt_url_is_chat_completions(cfg->stt_url);
    const bool local_mp = is_local && !local_chat;

    if (wav_len < HK_STT_WAV_HEADER_BYTES || wav_len > HK_STT_WAV_BUF_BYTES) {
        ESP_LOGW(TAG, "STT invalid WAV length: %u", (unsigned)wav_len);
        goto cleanup;
    }

    const char *prefix_ptr = NULL;
    size_t prefix_len = 0;
    const char *suffix_ptr = NULL;
    size_t suffix_len = 0;
    size_t total_body_len = 0;
    const char *content_type = "application/json";
    char ct_mp[96] = {0};

    if (!is_local) {
        const char *model = cfg->stt_model[0] ? cfg->stt_model : HK_STT_DEFAULT_MODEL;
        if (!hk_stt_build_gemini_url(model, s_url_buf, HK_STT_URL_MAX)) {
            ESP_LOGW(TAG, "STT invalid model configuration");
            goto cleanup;
        }
        size_t b64_len = hk_stt_base64_len(wav_len);
        prefix_ptr = HK_STT_JSON_PREFIX;
        prefix_len = sizeof(HK_STT_JSON_PREFIX) - 1U;
        suffix_ptr = HK_STT_JSON_SUFFIX;
        suffix_len = sizeof(HK_STT_JSON_SUFFIX) - 1U;
        if (b64_len == 0 || b64_len > (size_t)INT_MAX - prefix_len - suffix_len) {
            ESP_LOGW(TAG, "STT request body exceeds limit");
            goto cleanup;
        }
        total_body_len = prefix_len + b64_len + suffix_len;
        size_t klen = strlen(cfg->stt_key);
        if (klen == 0 || klen > HK_KEY_MAX) {
            goto cleanup;
        }
        memcpy(s_key_hdr, cfg->stt_key, klen + 1U);
    } else {
        if (!cfg->stt_url[0] || !hk_voice_url_allowed(cfg->stt_url)) {
            ESP_LOGW(TAG, "STT invalid local URL");
            goto cleanup;
        }
        snprintf(s_url_buf, HK_STT_URL_MAX, "%s", cfg->stt_url);
        const char *model = cfg->stt_model[0] ? cfg->stt_model : HK_STT_LOCAL_DEFAULT_MODEL;

        if (local_chat) {
            cJSON *mj = cJSON_CreateString(model);
            char *mjson = mj ? cJSON_PrintUnformatted(mj) : NULL;
            cJSON_Delete(mj);
            if (!mjson) {
                goto cleanup;
            }
            size_t mid_len = sizeof(HK_STT_LOCAL_CHAT_MID) - 1U;
            size_t mjson_len = strlen(mjson);
            size_t pcap = 10U + mjson_len + mid_len + 1U;
            dyn_prefix = (char *)hk_psram_alloc(pcap);
            if (!dyn_prefix) {
                cJSON_free(mjson);
                goto cleanup;
            }
            int pn = snprintf(dyn_prefix, pcap, "{\"model\":%s%s", mjson, HK_STT_LOCAL_CHAT_MID);
            cJSON_free(mjson);
            if (pn <= 0 || (size_t)pn >= pcap) {
                goto cleanup;
            }
            prefix_ptr = dyn_prefix;
            prefix_len = (size_t)pn;
            suffix_ptr = HK_STT_LOCAL_CHAT_SUFFIX;
            suffix_len = sizeof(HK_STT_LOCAL_CHAT_SUFFIX) - 1U;
            size_t b64_len = hk_stt_base64_len(wav_len);
            if (b64_len == 0 || b64_len > (size_t)INT_MAX - prefix_len - suffix_len) {
                goto cleanup;
            }
            total_body_len = prefix_len + b64_len + suffix_len;
        } else {
            /* Standard OpenAI /v1/audio/transcriptions multipart/form-data */
            snprintf(ct_mp, sizeof(ct_mp), "multipart/form-data; boundary=%s", HK_STT_MP_BOUNDARY);
            content_type = ct_mp;
            dyn_prefix = (char *)hk_psram_alloc(256);
            dyn_suffix = (char *)hk_psram_alloc(640);
            if (!dyn_prefix || !dyn_suffix) {
                goto cleanup;
            }
            int pn = snprintf(dyn_prefix, 256,
                              "--%s\r\n"
                              "Content-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n"
                              "Content-Type: audio/wav\r\n\r\n",
                              HK_STT_MP_BOUNDARY);
            int sn = snprintf(dyn_suffix, 640,
                              "\r\n--%s\r\n"
                              "Content-Disposition: form-data; name=\"model\"\r\n\r\n%s"
                              "\r\n--%s\r\n"
                              "Content-Disposition: form-data; name=\"language\"\r\n\r\nzh"
                              "\r\n--%s\r\n"
                              "Content-Disposition: form-data; name=\"response_format\"\r\n\r\njson"
                              "\r\n--%s\r\n"
                              "Content-Disposition: form-data; name=\"prompt\"\r\n\r\n"
                              "請以香港繁體中文（廣東話）轉錄。"
                              "\r\n--%s--\r\n",
                              HK_STT_MP_BOUNDARY, model,
                              HK_STT_MP_BOUNDARY,
                              HK_STT_MP_BOUNDARY,
                              HK_STT_MP_BOUNDARY,
                              HK_STT_MP_BOUNDARY);
            if (pn <= 0 || pn >= 256 || sn <= 0 || sn >= 640) {
                goto cleanup;
            }
            prefix_ptr = dyn_prefix;
            prefix_len = (size_t)pn;
            suffix_ptr = dyn_suffix;
            suffix_len = (size_t)sn;
            total_body_len = prefix_len + wav_len + suffix_len;
        }

        if (cfg->stt_key[0] != '\0') {
            snprintf(s_key_hdr, HK_STT_AUTH_HDR_MAX, "Bearer %s", cfg->stt_key);
        } else {
            s_key_hdr[0] = '\0';
        }
    }

    if (!is_current_gen(my_gen)) {
        cancelled = true;
        goto cleanup;
    }

    esp_http_client_config_t http_cfg = {
        .url = s_url_buf,
        .method = HTTP_METHOD_POST,
        .timeout_ms = HK_STT_HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
    };
    client = esp_http_client_init(&http_cfg);
    if (!client) {
        ESP_LOGE(TAG, "STT http init failed");
        goto cleanup;
    }

    esp_err_t herr = esp_http_client_set_header(client, "Content-Type", content_type);
    if (herr == ESP_OK && !is_local) {
        herr = esp_http_client_set_header(client, "x-goog-api-key", s_key_hdr);
    } else if (herr == ESP_OK && is_local && s_key_hdr[0] != '\0') {
        herr = esp_http_client_set_header(client, "Authorization", s_key_hdr);
    }
    secure_zero(s_key_hdr, HK_STT_AUTH_HDR_MAX);

    if (herr != ESP_OK) {
        ESP_LOGE(TAG, "STT header set failed: %s", esp_err_to_name(herr));
        goto cleanup;
    }

    if (!is_current_gen(my_gen)) {
        cancelled = true;
        goto cleanup;
    }

    int64_t deadline_us = esp_timer_get_time() + HK_STT_DEADLINE_US;
    if (deadline_expired(deadline_us)) {
        ESP_LOGW(TAG, "STT deadline exceeded before open");
        goto cleanup;
    }

    esp_err_t err = esp_http_client_open(client, (int)total_body_len);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "STT open failed: %s", esp_err_to_name(err));
        goto cleanup;
    }
    opened = true;

    if (!http_write_all(client, my_gen, deadline_us, prefix_ptr, prefix_len, &cancelled)) {
        goto cleanup;
    }

    if (local_mp) {
        size_t off = 0;
        while (off < wav_len) {
            if (deadline_expired(deadline_us)) {
                ESP_LOGW(TAG, "STT deadline exceeded during wav write");
                goto cleanup;
            }
            size_t raw_n = wav_len - off;
            if (raw_n > HK_STT_B64_CHUNK_BYTES) {
                raw_n = HK_STT_B64_CHUNK_BYTES;
            }
            lock_take();
            if (!is_current_gen(my_gen)) {
                lock_give();
                cancelled = true;
                goto cleanup;
            }
            memcpy(s_b64_chunk, s_wav_buf + off, raw_n);
            lock_give();
            if (!http_write_all(client, my_gen, deadline_us, s_b64_chunk, raw_n, &cancelled)) {
                goto cleanup;
            }
            off += raw_n;
        }
    } else {
        size_t off = 0;
        while (off < wav_len) {
            if (deadline_expired(deadline_us)) {
                ESP_LOGW(TAG, "STT deadline exceeded during encode");
                goto cleanup;
            }
            size_t raw_n = wav_len - off;
            if (raw_n > HK_STT_B64_RAW_SLICE) {
                raw_n = HK_STT_B64_RAW_SLICE;
            }
            size_t b64_n = 0;
            lock_take();
            if (!is_current_gen(my_gen)) {
                lock_give();
                cancelled = true;
                goto cleanup;
            }
            b64_n = hk_stt_base64_encode(s_wav_buf + off, raw_n, s_b64_chunk, HK_STT_B64_CHUNK_BYTES);
            lock_give();

            if (b64_n == 0) {
                ESP_LOGE(TAG, "STT base64 encode failed");
                goto cleanup;
            }
            if (!http_write_all(client, my_gen, deadline_us, s_b64_chunk, b64_n, &cancelled)) {
                goto cleanup;
            }
            off += raw_n;
        }
    }

    if (!http_write_all(client, my_gen, deadline_us, suffix_ptr, suffix_len, &cancelled)) {
        goto cleanup;
    }

    if (!is_current_gen(my_gen)) {
        cancelled = true;
        goto cleanup;
    }
    if (deadline_expired(deadline_us)) {
        ESP_LOGW(TAG, "STT deadline exceeded before headers");
        goto cleanup;
    }

    int64_t content_len = esp_http_client_fetch_headers(client);
    if (content_len < 0) {
        ESP_LOGW(TAG, "STT fetch_headers failed: %lld", (long long)content_len);
        goto cleanup;
    }

    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGW(TAG, "STT HTTP status %d", status);
        goto cleanup;
    }
    if (content_len > (int64_t)(HK_STT_RESP_BUF_BYTES - 1U)) {
        ESP_LOGW(TAG, "STT response Content-Length too large: %lld", (long long)content_len);
        goto cleanup;
    }

    size_t resp_len = 0;
    for (;;) {
        if (!is_current_gen(my_gen)) {
            cancelled = true;
            goto cleanup;
        }
        if (deadline_expired(deadline_us)) {
            ESP_LOGW(TAG, "STT deadline exceeded during read (bytes=%u)", (unsigned)resp_len);
            goto cleanup;
        }
        if (resp_len >= HK_STT_RESP_BUF_BYTES - 1U) {
            char extra = 0;
            int r_extra = esp_http_client_read(client, &extra, 1);
            if (r_extra == 0 && esp_http_client_is_complete_data_received(client)) {
                break;
            }
            ESP_LOGW(TAG, "STT response exceeded %u bytes", (unsigned)(HK_STT_RESP_BUF_BYTES - 1U));
            goto cleanup;
        }
        int r = esp_http_client_read(client, s_resp_buf + resp_len,
                                     (int)(HK_STT_RESP_BUF_BYTES - 1U - resp_len));
        if (r < 0) {
            ESP_LOGW(TAG, "STT read failed: %d (bytes=%u)", r, (unsigned)resp_len);
            goto cleanup;
        }
        if (r == 0) {
            if (esp_http_client_is_complete_data_received(client)) {
                break;
            }
            ESP_LOGW(TAG, "STT response ended early: bytes=%u", (unsigned)resp_len);
            goto cleanup;
        }
        resp_len += (size_t)r;
    }
    s_resp_buf[resp_len] = '\0';

    if (resp_len == 0) {
        ESP_LOGW(TAG, "STT empty response");
        goto cleanup;
    }

    bool parsed = is_local
                      ? hk_stt_parse_openai_response(s_resp_buf, s_parsed_buf, HK_STT_TEXT_BUF_BYTES)
                      : hk_stt_parse_gemini_response(s_resp_buf, s_parsed_buf, HK_STT_TEXT_BUF_BYTES);
    if (!parsed) {
        ESP_LOGW(TAG, "STT response parse failed (bytes=%u)", (unsigned)resp_len);
        goto cleanup;
    }

    ESP_LOGI(TAG, "%s stt done: wav=%uB resp=%uB",
             is_local ? "local" : "gemini", (unsigned)wav_len, (unsigned)resp_len);
    ok = true;

cleanup:
    if (opened && client) {
        esp_http_client_close(client);
    }
    if (client) {
        esp_http_client_cleanup(client);
    }
    if (dyn_prefix) {
        hk_psram_free(dyn_prefix);
    }
    if (dyn_suffix) {
        hk_psram_free(dyn_suffix);
    }
    secure_zero(s_key_hdr, HK_STT_AUTH_HDR_MAX);
    s_url_buf[0] = '\0';
    s_resp_buf[0] = '\0';
    (void)cancelled;
    return ok;
}

/* Single persistent worker task, never deleted (deleting a task created with
 * MALLOC_CAP_SPIRAM can require internal RAM). All buffers are pre-allocated
 * in ensure_resources() before this task is created. */
static void stt_worker_task(void *arg)
{
    (void)arg;
    uint32_t last_gen = 0;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        lock_take();
        uint32_t my_gen = s_req_gen_slot;
        size_t wav_len = s_req_wav_len;
        lock_give();

        uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
        if (my_gen == 0 || my_gen == last_gen ||
            gs_gen(gs) != my_gen || gs_state(gs) != MUSE_STT_RUNNING) {
            continue;
        }
        last_gen = my_gen;

        hk_voice_config_get(s_work_cfg);
        if (!cfg_ready_for_stt(s_work_cfg)) {
            secure_zero(s_work_cfg, sizeof(*s_work_cfg));
            set_state_if_gen(my_gen, MUSE_STT_FAILED);
            continue;
        }

        s_parsed_buf[0] = '\0';
        bool ok = perform_stt_http(my_gen, s_work_cfg, wav_len);
        secure_zero(s_work_cfg, sizeof(*s_work_cfg));

        if (ok) {
            if (!publish_text_if_gen(my_gen, s_parsed_buf)) {
                set_state_if_gen(my_gen, MUSE_STT_FAILED);
            }
        } else {
            set_state_if_gen(my_gen, MUSE_STT_FAILED);
        }
        secure_zero(s_parsed_buf, HK_STT_TEXT_BUF_BYTES);
    }
}

static void release_unstarted_resources(void)
{
    if (s_worker) {
        return;
    }
    if (s_key_hdr) {
        secure_zero(s_key_hdr, HK_STT_AUTH_HDR_MAX);
        hk_psram_free(s_key_hdr);
        s_key_hdr = NULL;
    }
    if (s_url_buf) {
        hk_psram_free(s_url_buf);
        s_url_buf = NULL;
    }
    if (s_work_cfg) {
        secure_zero(s_work_cfg, sizeof(*s_work_cfg));
        hk_psram_free(s_work_cfg);
        s_work_cfg = NULL;
    }
    if (s_b64_chunk) {
        hk_psram_free(s_b64_chunk);
        s_b64_chunk = NULL;
    }
    if (s_resp_buf) {
        hk_psram_free(s_resp_buf);
        s_resp_buf = NULL;
    }
    if (s_parsed_buf) {
        hk_psram_free(s_parsed_buf);
        s_parsed_buf = NULL;
    }
    if (s_text_buf) {
        hk_psram_free(s_text_buf);
        s_text_buf = NULL;
    }
    if (s_wav_buf) {
        hk_psram_free(s_wav_buf);
        s_wav_buf = NULL;
    }
    if (s_lock) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
    }
}
#endif

static bool ensure_resources(void)
{
#ifndef HK_HOST_TEST
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            release_unstarted_resources();
            return false;
        }
    }
#endif
    if (!s_wav_buf) {
        s_wav_buf = (uint8_t *)hk_psram_alloc(HK_STT_WAV_BUF_BYTES);
        if (!s_wav_buf) {
#ifndef HK_HOST_TEST
            release_unstarted_resources();
#endif
            return false;
        }
    }
    if (!s_text_buf) {
        s_text_buf = (char *)hk_psram_alloc(HK_STT_TEXT_BUF_BYTES);
        if (!s_text_buf) {
#ifndef HK_HOST_TEST
            release_unstarted_resources();
#endif
            return false;
        }
        s_text_buf[0] = '\0';
    }
    if (!s_parsed_buf) {
        s_parsed_buf = (char *)hk_psram_alloc(HK_STT_TEXT_BUF_BYTES);
        if (!s_parsed_buf) {
#ifndef HK_HOST_TEST
            release_unstarted_resources();
#endif
            return false;
        }
        s_parsed_buf[0] = '\0';
    }
#ifndef HK_HOST_TEST
    if (!s_resp_buf) {
        s_resp_buf = (char *)hk_psram_alloc(HK_STT_RESP_BUF_BYTES);
        if (!s_resp_buf) {
            release_unstarted_resources();
            return false;
        }
        s_resp_buf[0] = '\0';
    }
    if (!s_b64_chunk) {
        s_b64_chunk = (char *)hk_psram_alloc(HK_STT_B64_CHUNK_BYTES);
        if (!s_b64_chunk) {
            release_unstarted_resources();
            return false;
        }
    }
    if (!s_work_cfg) {
        s_work_cfg = (hk_voice_cfg_t *)hk_psram_alloc(sizeof(*s_work_cfg));
        if (!s_work_cfg) {
            release_unstarted_resources();
            return false;
        }
        memset(s_work_cfg, 0, sizeof(*s_work_cfg));
    }
    if (!s_url_buf) {
        s_url_buf = (char *)hk_psram_alloc(HK_STT_URL_MAX);
        if (!s_url_buf) {
            release_unstarted_resources();
            return false;
        }
        s_url_buf[0] = '\0';
    }
    if (!s_key_hdr) {
        s_key_hdr = (char *)hk_psram_alloc(HK_STT_AUTH_HDR_MAX);
        if (!s_key_hdr) {
            release_unstarted_resources();
            return false;
        }
        s_key_hdr[0] = '\0';
    }
    if (!s_worker) {
        if (xTaskCreateWithCaps(stt_worker_task, "hk_stt", HK_STT_TASK_STACK,
                                NULL, HK_STT_TASK_PRIORITY, &s_worker,
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            s_worker = NULL;
            release_unstarted_resources();
            return false;
        }
    }
#endif
    return true;
}

static bool hk_stt_enabled(void)
{
    hk_voice_cfg_t *cfg = (hk_voice_cfg_t *)hk_psram_alloc(sizeof(*cfg));
    if (!cfg) {
        return false;
    }
    hk_voice_config_get(cfg);
    bool ready = cfg_ready_for_stt(cfg);
    secure_zero(cfg, sizeof(*cfg));
    hk_psram_free(cfg);
    return ready;
}

static void hk_stt_cancel(void)
{
    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    for (;;) {
        uint32_t next = pack_gs(next_gen(gs_gen(cur)), MUSE_STT_IDLE);
        if (atomic_compare_exchange_strong_explicit(&s_gen_state, &cur, next,
                                                    memory_order_release,
                                                    memory_order_acquire)) {
            return;
        }
    }
}

static bool hk_stt_begin(void)
{
    hk_stt_cancel();

    if (!hk_stt_enabled() || !ensure_resources()) {
        return false;
    }

    lock_take();
    s_pcm_bytes = 0;
    s_text_buf[0] = '\0';
    s_text_len = 0;
    s_text_gen = 0;
    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    uint32_t gen = 0;
    for (;;) {
        gen = next_gen(gs_gen(cur));
        uint32_t next = pack_gs(gen, MUSE_STT_RECORDING);
        if (atomic_compare_exchange_strong_explicit(&s_gen_state, &cur, next,
                                                    memory_order_release,
                                                    memory_order_acquire)) {
            break;
        }
    }
    s_rec_gen = gen;
    lock_give();
    return true;
}

static void hk_stt_audio(const int16_t *pcm, size_t frames)
{
    if (!pcm || frames == 0 || !s_wav_buf) {
        return;
    }
    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_state(gs) != MUSE_STT_RECORDING) {
        return;
    }

    size_t max_frames = HK_STT_MAX_PCM_BYTES / sizeof(int16_t);
    size_t in_bytes = (frames > max_frames) ? HK_STT_MAX_PCM_BYTES : (frames * sizeof(int16_t));

    lock_take();
    gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_state(gs) == MUSE_STT_RECORDING && gs_gen(gs) == s_rec_gen) {
        size_t avail = (s_pcm_bytes < HK_STT_MAX_PCM_BYTES)
                           ? (HK_STT_MAX_PCM_BYTES - s_pcm_bytes)
                           : 0;
        size_t to_copy = (in_bytes < avail) ? in_bytes : avail;
        if (to_copy > 0) {
            memcpy(s_wav_buf + HK_STT_WAV_HEADER_BYTES + s_pcm_bytes, pcm, to_copy);
            s_pcm_bytes += to_copy;
        }
    }
    lock_give();
}

static bool hk_stt_finish(void)
{
    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_state(gs) != MUSE_STT_RECORDING || !s_wav_buf) {
        return false;
    }

    bool started = false;
#ifdef HK_HOST_TEST
    uint32_t req_gen = 0;
#endif
    size_t wav_len = 0;

    lock_take();
    gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_state(gs) == MUSE_STT_RECORDING && gs_gen(gs) == s_rec_gen) {
        uint32_t cur_gen = gs_gen(gs);
        if (s_pcm_bytes == 0) {
            uint32_t expected = gs;
            uint32_t next = pack_gs(next_gen(cur_gen), MUSE_STT_IDLE);
            (void)atomic_compare_exchange_strong_explicit(&s_gen_state, &expected, next,
                                                          memory_order_release,
                                                          memory_order_acquire);
        } else {
            uint32_t expected = gs;
            uint32_t next = pack_gs(cur_gen, MUSE_STT_RUNNING);
            wav_len = HK_STT_WAV_HEADER_BYTES + s_pcm_bytes;
            hk_stt_write_wav_header(s_wav_buf, (uint32_t)s_pcm_bytes, HK_STT_SAMPLE_RATE);
#ifndef HK_HOST_TEST
            s_req_gen_slot = cur_gen;
            s_req_wav_len = wav_len;
#endif
            if (atomic_compare_exchange_strong_explicit(&s_gen_state, &expected, next,
                                                        memory_order_release,
                                                        memory_order_acquire)) {
#ifdef HK_HOST_TEST
                req_gen = cur_gen;
#endif
                started = true;
            }
        }
    }
    lock_give();

    if (!started) {
        return false;
    }
#ifndef HK_HOST_TEST
    xTaskNotifyGive(s_worker);
#else
    s_host_last_gen = req_gen;
    s_host_last_wav_len = wav_len;
    s_host_dispatch_count++;
#endif
    return true;
}

static muse_stt_state_t hk_stt_state(void)
{
    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    return gs_state(gs);
}

static size_t hk_stt_take_text(char *out, size_t cap)
{
    if (!out || cap == 0 || !s_text_buf) {
        return 0;
    }
    out[0] = '\0';

    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_state(gs) != MUSE_STT_DONE) {
        return 0;
    }

    size_t n = 0;
    lock_take();
    gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    uint32_t cur_gen = gs_gen(gs);
    if (gs_state(gs) == MUSE_STT_DONE && s_text_gen == cur_gen && s_text_len > 0) {
        uint32_t expected = pack_gs(cur_gen, MUSE_STT_DONE);
        uint32_t next = pack_gs(next_gen(cur_gen), MUSE_STT_IDLE);
        if (atomic_compare_exchange_strong_explicit(&s_gen_state, &expected, next,
                                                    memory_order_release,
                                                    memory_order_acquire)) {
            n = s_text_len;
            if (n >= cap) {
                n = cap - 1U;
                while (n > 0 && ((unsigned char)s_text_buf[n] & 0xC0U) == 0x80U) {
                    n--;
                }
            }
            if (n > 0) {
                memcpy(out, s_text_buf, n);
            }
            out[n] = '\0';
            secure_zero(s_text_buf, s_text_len + 1U);
            s_text_len = 0;
            s_text_gen = 0;
        }
    }
    lock_give();
    return n;
}

static const muse_stt_provider_t s_provider = {
    .enabled = hk_stt_enabled,
    .begin = hk_stt_begin,
    .audio = hk_stt_audio,
    .finish = hk_stt_finish,
    .state = hk_stt_state,
    .take_text = hk_stt_take_text,
    .cancel = hk_stt_cancel,
};

const muse_stt_provider_t *hk_stt_get_provider(void)
{
    return &s_provider;
}

#ifdef HK_HOST_TEST
void hk_stt_host_reset(void)
{
    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    while (!atomic_compare_exchange_strong_explicit(&s_gen_state, &cur, 0,
                                                    memory_order_release,
                                                    memory_order_acquire)) {
    }
    s_pcm_bytes = 0;
    s_rec_gen = 0;
    s_text_len = 0;
    s_text_gen = 0;
    s_host_last_gen = 0;
    s_host_last_wav_len = 0;
    s_host_dispatch_count = 0;
    if (s_text_buf) {
        s_text_buf[0] = '\0';
    }
    if (s_parsed_buf) {
        s_parsed_buf[0] = '\0';
    }
}

uint32_t hk_stt_host_last_gen(void)
{
    return s_host_last_gen;
}

size_t hk_stt_host_last_wav_len(void)
{
    return s_host_last_wav_len;
}

unsigned hk_stt_host_dispatch_count(void)
{
    return s_host_dispatch_count;
}

const uint8_t *hk_stt_host_wav_buf(void)
{
    return s_wav_buf;
}

bool hk_stt_host_finish_req(uint32_t gen, const char *json_response)
{
    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_gen(gs) != gen || gs_state(gs) != MUSE_STT_RUNNING || !s_parsed_buf) {
        return false;
    }
    if (!hk_stt_parse_gemini_response(json_response, s_parsed_buf, HK_STT_TEXT_BUF_BYTES)) {
        set_state_if_gen(gen, MUSE_STT_FAILED);
        s_parsed_buf[0] = '\0';
        return false;
    }
    bool ok = publish_text_if_gen(gen, s_parsed_buf);
    if (!ok) {
        set_state_if_gen(gen, MUSE_STT_FAILED);
    }
    secure_zero(s_parsed_buf, HK_STT_TEXT_BUF_BYTES);
    return ok;
}

bool hk_stt_host_fail_req(uint32_t gen)
{
    return set_state_if_gen(gen, MUSE_STT_FAILED);
}

bool hk_stt_host_publish_text(uint32_t gen, const char *text)
{
    return publish_text_if_gen(gen, text);
}

size_t hk_stt_host_text_len(void)
{
    return s_text_len;
}
#endif
