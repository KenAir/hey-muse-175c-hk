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

#include "hk_tts_router.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "hk_stt_format.h"
#include "hk_tts_format.h"
#include "hk_voice_config.h"
#include "hk_voice_presets.h"

#ifndef HK_HOST_TEST
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "hk_tts";
#endif

#define HK_TTS_TASK_STACK       8192
#define HK_TTS_TASK_PRIORITY    3
#define HK_TTS_HTTP_TIMEOUT_MS  30000
#define HK_TTS_CHUNK_MAX_BYTES  120
#define HK_TTS_CHUNK_BUF_BYTES  129
#define HK_TTS_HTTP_CHUNK_BYTES   2048
#define HK_TTS_DECODE_CHUNK_BYTES (HK_TTS_HTTP_CHUNK_BYTES + 16)
#define HK_TTS_RING_WAIT_MS     15000
#define HK_TTS_POLL_MS          5
#define HK_TTS_AUTH_HDR_MAX     (HK_KEY_MAX + 16)
#define HK_TTS_URL_MAX          (HK_URL_MAX + 64)
#define HK_TTS_SSML_MAX         ((HK_TTS_CHUNK_MAX_BYTES * 6) + 320)

typedef bool (*hk_tts_test_playback_cb_t)(const char *text);

/* Packed (gen << 2) | (muse_tts_state_t & 3U).
 * Only the session task increments gen; the worker updates state via CAS
 * matching its own gen so a stale fetch can never overwrite cancel()/start(). */
static _Atomic uint32_t s_gen_state = 0;
static _Atomic uint32_t s_ring_gen = 0;
static _Atomic(hk_tts_test_playback_cb_t) s_test_playback_cb = NULL;

static uint8_t *s_ring_storage = NULL;
static hk_ring_t s_ring;
static char *s_req_text = NULL;
static uint32_t s_req_gen_slot = 0;

#ifndef HK_HOST_TEST
static SemaphoreHandle_t s_req_lock = NULL;
static TaskHandle_t s_worker = NULL;
static char *s_work_text = NULL;
static char *s_chunk_buf = NULL;
static hk_voice_cfg_t *s_work_cfg = NULL;
static uint8_t *s_http_chunk = NULL;
static uint8_t *s_decode_chunk = NULL;
#else
static uint32_t s_host_last_gen = 0;
static unsigned s_host_dispatch_count = 0;
static char s_host_last_text[HK_TTS_MAX_TEXT_BYTES + 1];
#endif

static uint32_t pack_gs(uint32_t gen, muse_tts_state_t st)
{
    return (gen << 2) | ((uint32_t)st & 3U);
}

static uint32_t gs_gen(uint32_t gs)
{
    return gs >> 2;
}

static muse_tts_state_t gs_state(uint32_t gs)
{
    return (muse_tts_state_t)(gs & 3U);
}

static uint32_t next_gen(uint32_t cur)
{
    uint32_t g = (cur + 1U) & 0x3FFFFFFFU;
    return g == 0 ? 1U : g;
}

static bool set_state_if_gen(uint32_t my_gen, muse_tts_state_t new_st)
{
    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    while (gs_gen(cur) == my_gen) {
        uint32_t next = pack_gs(my_gen, new_st);
        if (atomic_compare_exchange_weak_explicit(&s_gen_state, &cur, next,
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

static bool region_chars_ok(const char *s)
{
    if (!s || s[0] == '\0') {
        return false;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok || i >= HK_REGION_MAX) {
            return false;
        }
    }
    return true;
}

static bool cfg_ready_for_tts(const hk_voice_cfg_t *cfg)
{
    if (!cfg) {
        return false;
    }
    switch (cfg->tts_mode) {
    case HK_TTS_GEMINI: {
        if (cfg->tts_key[0] == '\0') {
            return false;
        }
        const char *model = hk_tts_resolve_model(HK_TTS_GEMINI, cfg->tts_model);
        char url_tmp[HK_TTS_URL_MAX];
        return hk_stt_build_gemini_url(model, url_tmp, sizeof(url_tmp));
    }
    case HK_TTS_MINIMAX:
        return cfg->tts_key[0] != '\0';
    case HK_TTS_AZURE: {
        const char *region = cfg->tts_region[0] ? cfg->tts_region : HK_AZURE_DEFAULT_REGION;
        return cfg->tts_key[0] != '\0' && region_chars_ok(region);
    }
    case HK_TTS_RELAY:
        return cfg->tts_url[0] != '\0' && hk_voice_url_allowed(cfg->tts_url);
    case HK_TTS_OFF:
    default:
        return false;
    }
}

#ifndef HK_HOST_TEST
static bool is_current_gen(uint32_t gen)
{
    return gs_gen(atomic_load_explicit(&s_gen_state, memory_order_acquire)) == gen;
}

static bool push_to_ring(uint32_t my_gen, const char *provider_name,
                         const uint8_t *data, size_t len, size_t *total_written)
{
    size_t off = 0;
    size_t rem = len;
    bool wait_started = false;
    TickType_t full_since = 0;

    while (rem > 0) {
        if (!is_current_gen(my_gen)) {
            return false;
        }
        size_t w = hk_ring_write(&s_ring, data + off, rem);
        if (w > 0) {
            off += w;
            rem -= w;
            *total_written += w;
            wait_started = false;
            continue;
        }
        TickType_t now = xTaskGetTickCount();
        if (!wait_started) {
            full_since = now;
            wait_started = true;
        } else if ((now - full_since) >= pdMS_TO_TICKS(HK_TTS_RING_WAIT_MS)) {
            ESP_LOGW(TAG, "TTS ring stall timeout (%s): bytes=%u",
                     provider_name, (unsigned)*total_written);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(HK_TTS_POLL_MS));
    }
    return true;
}

static bool perform_tts_http(uint32_t my_gen, const hk_voice_cfg_t *cfg,
                             const char *text, size_t chunk_idx, size_t *bytes_out)
{
    char *url = (char *)hk_psram_alloc(HK_TTS_URL_MAX);
    char *auth_hdr = (char *)hk_psram_alloc(HK_TTS_AUTH_HDR_MAX);
    char *ssml_buf = NULL;
    char *json_body = NULL;
    esp_http_client_handle_t client = NULL;
    bool opened = false;
    bool cancelled = false;
    bool ok = false;
    size_t total_written = 0;
    const char *provider_name = "off";

    if (bytes_out) {
        *bytes_out = 0;
    }

    if (!url || !auth_hdr) {
        ESP_LOGE(TAG, "TTS alloc failed for request buffers");
        goto cleanup;
    }
    url[0] = '\0';
    auth_hdr[0] = '\0';

    const char *body = NULL;
    size_t body_len = 0;
    const char *content_type = "application/json";

    if (cfg->tts_mode == HK_TTS_GEMINI) {
        provider_name = "gemini";
        const char *model = hk_tts_resolve_model(HK_TTS_GEMINI, cfg->tts_model);
        if (!hk_stt_build_gemini_url(model, url, HK_TTS_URL_MAX)) {
            ESP_LOGW(TAG, "TTS invalid Gemini model");
            goto cleanup;
        }
        json_body = hk_tts_build_gemini_body_ex(text, cfg->tts_voice, cfg->tts_speed, cfg->tts_tone);
        if (!json_body) {
            ESP_LOGE(TAG, "TTS body build failed (%s)", provider_name);
            goto cleanup;
        }
        body = json_body;
        body_len = strlen(json_body);
        snprintf(auth_hdr, HK_TTS_AUTH_HDR_MAX, "%s", cfg->tts_key);
    } else if (cfg->tts_mode == HK_TTS_AZURE) {
        provider_name = "azure";
        const char *region = cfg->tts_region[0] ? cfg->tts_region : HK_AZURE_DEFAULT_REGION;
        if (!region_chars_ok(region)) {
            ESP_LOGW(TAG, "TTS invalid region (mode=%d)", (int)cfg->tts_mode);
            goto cleanup;
        }
        int n = snprintf(url, HK_TTS_URL_MAX,
                         "https://%s.tts.speech.microsoft.com/cognitiveservices/v1", region);
        if (n <= 0 || (size_t)n >= HK_TTS_URL_MAX) {
            ESP_LOGW(TAG, "TTS URL build failed (%s)", provider_name);
            goto cleanup;
        }
        ssml_buf = (char *)hk_psram_alloc(HK_TTS_SSML_MAX);
        if (!ssml_buf) {
            ESP_LOGE(TAG, "TTS SSML alloc failed (%s)", provider_name);
            goto cleanup;
        }
        const char *voice = hk_tts_resolve_voice(HK_TTS_AZURE, cfg->tts_voice);
        body_len = hk_tts_build_azure_ssml_ex(text, voice, cfg->tts_speed, cfg->tts_pitch,
                                              ssml_buf, HK_TTS_SSML_MAX);
        if (body_len == 0) {
            ESP_LOGW(TAG, "TTS SSML build failed (%s)", provider_name);
            goto cleanup;
        }
        body = ssml_buf;
        content_type = "application/ssml+xml";
        snprintf(auth_hdr, HK_TTS_AUTH_HDR_MAX, "%s", cfg->tts_key);
    } else if (cfg->tts_mode == HK_TTS_MINIMAX) {
        provider_name = "minimax";
        snprintf(url, HK_TTS_URL_MAX, "https://api.minimax.io/v1/t2a_v2");
        json_body = hk_tts_build_minimax_body_ex(text, cfg->tts_model, cfg->tts_voice,
                                                 cfg->tts_speed, cfg->tts_pitch, cfg->tts_tone);
        if (!json_body) {
            ESP_LOGE(TAG, "TTS body build failed (%s)", provider_name);
            goto cleanup;
        }
        body = json_body;
        body_len = strlen(json_body);
        snprintf(auth_hdr, HK_TTS_AUTH_HDR_MAX, "Bearer %s", cfg->tts_key);
    } else if (cfg->tts_mode == HK_TTS_RELAY) {
        provider_name = "relay";
        if (!hk_voice_url_allowed(cfg->tts_url)) {
            ESP_LOGW(TAG, "TTS URL rejected (%s)", provider_name);
            goto cleanup;
        }
        snprintf(url, HK_TTS_URL_MAX, "%s", cfg->tts_url);
        const char *model = hk_tts_resolve_model(HK_TTS_RELAY, cfg->tts_model);
        const char *voice = hk_tts_resolve_voice(HK_TTS_RELAY, cfg->tts_voice);
        json_body = hk_tts_build_relay_body_ex(text, model, voice, cfg->tts_speed);
        if (!json_body) {
            ESP_LOGE(TAG, "TTS body build failed (%s)", provider_name);
            goto cleanup;
        }
        body = json_body;
        body_len = strlen(json_body);
        if (cfg->tts_key[0] != '\0') {
            snprintf(auth_hdr, HK_TTS_AUTH_HDR_MAX, "Bearer %s", cfg->tts_key);
        }
    } else {
        ESP_LOGW(TAG, "TTS unsupported mode=%d", (int)cfg->tts_mode);
        goto cleanup;
    }

    if (!is_current_gen(my_gen)) {
        cancelled = true;
        goto cleanup;
    }

    esp_http_client_config_t http_cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = HK_TTS_HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
    };
    client = esp_http_client_init(&http_cfg);
    if (!client) {
        ESP_LOGE(TAG, "TTS http init failed (%s)", provider_name);
        goto cleanup;
    }

    esp_err_t herr = esp_http_client_set_header(client, "Content-Type", content_type);
    if (herr == ESP_OK && cfg->tts_mode == HK_TTS_GEMINI) {
        herr = esp_http_client_set_header(client, "x-goog-api-key", auth_hdr);
    } else if (herr == ESP_OK && cfg->tts_mode == HK_TTS_AZURE) {
        herr = esp_http_client_set_header(client, "Ocp-Apim-Subscription-Key", auth_hdr);
        if (herr == ESP_OK) {
            herr = esp_http_client_set_header(client, "X-Microsoft-OutputFormat",
                                              "audio-24khz-48kbitrate-mono-mp3");
        }
        if (herr == ESP_OK) {
            herr = esp_http_client_set_header(client, "User-Agent", "MuseGadgetHK");
        }
    } else if (herr == ESP_OK && cfg->tts_mode == HK_TTS_MINIMAX) {
        herr = esp_http_client_set_header(client, "Authorization", auth_hdr);
    } else if (herr == ESP_OK && cfg->tts_mode == HK_TTS_RELAY && auth_hdr[0] != '\0') {
        herr = esp_http_client_set_header(client, "Authorization", auth_hdr);
    }
    secure_zero(auth_hdr, HK_TTS_AUTH_HDR_MAX);

    if (herr != ESP_OK) {
        ESP_LOGE(TAG, "TTS header set failed (%s): %s", provider_name, esp_err_to_name(herr));
        goto cleanup;
    }

    if (!is_current_gen(my_gen)) {
        cancelled = true;
        goto cleanup;
    }

    esp_err_t err = esp_http_client_open(client, (int)body_len);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "TTS open failed (%s): %s", provider_name, esp_err_to_name(err));
        goto cleanup;
    }
    opened = true;

    size_t sent = 0;
    while (sent < body_len) {
        if (!is_current_gen(my_gen)) {
            cancelled = true;
            goto cleanup;
        }
        int w = esp_http_client_write(client, body + sent, (int)(body_len - sent));
        if (w <= 0) {
            ESP_LOGW(TAG, "TTS write failed (%s): %d", provider_name, w);
            goto cleanup;
        }
        sent += (size_t)w;
    }

    if (!is_current_gen(my_gen)) {
        cancelled = true;
        goto cleanup;
    }

    int64_t content_len = esp_http_client_fetch_headers(client);
    if (content_len < 0) {
        ESP_LOGW(TAG, "TTS fetch_headers failed (%s): %lld", provider_name, (long long)content_len);
        goto cleanup;
    }

    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        char err_snip[129];
        int er = esp_http_client_read(client, err_snip, sizeof(err_snip) - 1);
        if (er > 0) {
            for (int i = 0; i < er; i++) {
                unsigned char ch = (unsigned char)err_snip[i];
                if (ch < 0x20U || ch == 0x7FU) {
                    err_snip[i] = ' ';
                }
            }
            err_snip[er] = '\0';
            ESP_LOGW(TAG, "TTS HTTP status %d (%s): %s", status, provider_name, err_snip);
        } else {
            ESP_LOGW(TAG, "TTS HTTP status %d (%s)", status, provider_name);
        }
        goto cleanup;
    }

    bool id3_resolved = (chunk_idx == 0) || (cfg->tts_mode == HK_TTS_GEMINI);
    uint8_t id3_hdr[10] = {0};
    size_t id3_hdr_len = 0;
    size_t id3_skip_rem = 0;
    hk_minimax_sse_t mm_sse;
    hk_tts_minimax_sse_init(&mm_sse);
    hk_gemini_audio_t gm_audio;
    hk_tts_gemini_audio_init(&gm_audio);
    bool gemini_wav_sent = (chunk_idx > 0);
    hk_wav_strip_t wav_strip;
    hk_tts_wav_strip_init(&wav_strip);

    for (;;) {
        if (!is_current_gen(my_gen)) {
            cancelled = true;
            goto cleanup;
        }

        int r = esp_http_client_read(client, (char *)s_http_chunk, HK_TTS_HTTP_CHUNK_BYTES);
        if (r < 0) {
            ESP_LOGW(TAG, "TTS read failed (%s): %d (bytes=%u)",
                     provider_name, r, (unsigned)total_written);
            goto cleanup;
        }
        if (r == 0) {
            if (esp_http_client_is_complete_data_received(client)) {
                if (!id3_resolved && id3_hdr_len > 0) {
                    size_t skip = hk_tts_strip_id3v2(id3_hdr, id3_hdr_len, &id3_skip_rem);
                    if (skip < id3_hdr_len &&
                        !push_to_ring(my_gen, provider_name,
                                      id3_hdr + skip, id3_hdr_len - skip, &total_written)) {
                        goto cleanup;
                    }
                    id3_resolved = true;
                }
                break;
            }
            ESP_LOGW(TAG, "TTS stream ended early (%s): bytes=%u",
                     provider_name, (unsigned)total_written);
            goto cleanup;
        }

        const uint8_t *data = s_http_chunk;
        size_t rem = (size_t)r;

        if (cfg->tts_mode == HK_TTS_MINIMAX) {
            size_t dec = hk_tts_minimax_sse_feed(&mm_sse, s_http_chunk, (size_t)r,
                                                 s_decode_chunk, HK_TTS_DECODE_CHUNK_BYTES);
            if (dec == 0) {
                continue;
            }
            data = s_decode_chunk;
            rem = dec;
        } else if (cfg->tts_mode == HK_TTS_GEMINI) {
            size_t dec = hk_tts_gemini_audio_feed(&gm_audio, s_http_chunk, (size_t)r,
                                                  s_decode_chunk, HK_TTS_DECODE_CHUNK_BYTES);
            if (dec == 0) {
                continue;
            }
            if (!gemini_wav_sent) {
                uint8_t wav_hdr[44];
                hk_tts_write_stream_wav_header(wav_hdr, 24000U, 1U);
                if (!push_to_ring(my_gen, provider_name, wav_hdr, sizeof(wav_hdr), &total_written)) {
                    goto cleanup;
                }
                gemini_wav_sent = true;
            }
            data = s_decode_chunk;
            rem = dec;
        } else if (cfg->tts_mode == HK_TTS_RELAY && chunk_idx > 0) {
            size_t stripped = hk_tts_wav_strip_feed(&wav_strip, s_http_chunk, (size_t)r,
                                                    s_decode_chunk, HK_TTS_DECODE_CHUNK_BYTES);
            if (stripped == 0) {
                continue;
            }
            data = s_decode_chunk;
            rem = stripped;
        }

        if (!id3_resolved) {
            while (!id3_resolved && rem > 0) {
                id3_hdr[id3_hdr_len++] = *data++;
                rem--;
                bool prefix_ok = (id3_hdr_len == 1 && id3_hdr[0] == 'I') ||
                                 (id3_hdr_len == 2 && id3_hdr[0] == 'I' && id3_hdr[1] == 'D') ||
                                 (id3_hdr_len >= 3 && id3_hdr[0] == 'I' && id3_hdr[1] == 'D' && id3_hdr[2] == '3');
                if (!prefix_ok || id3_hdr_len == sizeof(id3_hdr)) {
                    size_t skip = hk_tts_strip_id3v2(id3_hdr, id3_hdr_len, &id3_skip_rem);
                    if (skip < id3_hdr_len &&
                        !push_to_ring(my_gen, provider_name,
                                      id3_hdr + skip, id3_hdr_len - skip, &total_written)) {
                        goto cleanup;
                    }
                    id3_resolved = true;
                }
            }
        }

        if (id3_skip_rem > 0 && rem > 0) {
            size_t skip = hk_tts_strip_id3v2(data, rem, &id3_skip_rem);
            data += skip;
            rem -= skip;
        }

        if (rem > 0 && !push_to_ring(my_gen, provider_name, data, rem, &total_written)) {
            goto cleanup;
        }
    }

    if (cfg->tts_mode == HK_TTS_MINIMAX && total_written == 0 && mm_sse.api_error) {
        ESP_LOGW(TAG, "TTS MiniMax API error: status_code=%ld status_msg=%s (model=%s voice=%s)",
                 (long)mm_sse.status_code,
                 mm_sse.status_msg[0] ? mm_sse.status_msg : "(none)",
                 hk_tts_resolve_model(HK_TTS_MINIMAX, cfg->tts_model),
                 hk_tts_resolve_voice(HK_TTS_MINIMAX, cfg->tts_voice));
        goto cleanup;
    }
    if (cfg->tts_mode == HK_TTS_GEMINI && total_written == 0 && gm_audio.api_error) {
        ESP_LOGW(TAG, "TTS Gemini API returned an error payload");
        goto cleanup;
    }

    if (total_written == 0) {
        ESP_LOGW(TAG, "TTS empty response (%s)", provider_name);
        goto cleanup;
    }

    ESP_LOGI(TAG, "%s chunk %u done: %u bytes",
             provider_name, (unsigned)chunk_idx, (unsigned)total_written);
    ok = true;

cleanup:
    if (bytes_out) {
        *bytes_out = total_written;
    }
    if (opened && client) {
        esp_http_client_close(client);
    }
    if (client) {
        esp_http_client_cleanup(client);
    }
    if (json_body) {
        cJSON_free(json_body);
    }
    if (ssml_buf) {
        hk_psram_free(ssml_buf);
    }
    if (auth_hdr) {
        secure_zero(auth_hdr, HK_TTS_AUTH_HDR_MAX);
        hk_psram_free(auth_hdr);
    }
    if (url) {
        hk_psram_free(url);
    }
    (void)cancelled;
    return ok;
}

/* Single persistent worker task, never deleted (deleting a task created with
 * MALLOC_CAP_SPIRAM can require internal RAM). All worker buffers are
 * pre-allocated in ensure_resources() before this task is created. */
static void tts_worker_task(void *arg)
{
    (void)arg;
    uint32_t last_gen = 0;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t my_gen = 0;

        if (xSemaphoreTake(s_req_lock, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        my_gen = s_req_gen_slot;
        memcpy(s_work_text, s_req_text, HK_TTS_MAX_TEXT_BYTES + 1);
        xSemaphoreGive(s_req_lock);

        uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
        if (my_gen == 0 || my_gen == last_gen ||
            gs_gen(gs) != my_gen || gs_state(gs) != MUSE_TTS_RUNNING) {
            continue;
        }
        last_gen = my_gen;

        hk_voice_config_get(s_work_cfg);
        if (!cfg_ready_for_tts(s_work_cfg) || s_work_text[0] == '\0') {
            secure_zero(s_work_cfg, sizeof(*s_work_cfg));
            set_state_if_gen(my_gen, MUSE_TTS_FAILED);
            continue;
        }

        /* Reset ring while s_ring_gen != my_gen so read() cannot touch it,
         * then publish s_ring_gen with release ordering. */
        hk_ring_reset(&s_ring);
        atomic_store_explicit(&s_ring_gen, my_gen, memory_order_release);

        size_t off = 0;
        size_t chunk_len = 0;
        size_t chunk_idx = 0;
        size_t total_bytes = 0;
        bool any_ok = false;

        while (is_current_gen(my_gen)) {
            size_t next = hk_tts_next_sentence(s_work_text, off, HK_TTS_CHUNK_MAX_BYTES, &chunk_len);
            if (next == 0 || chunk_len == 0) {
                break;
            }
            if (chunk_len > HK_TTS_CHUNK_MAX_BYTES) {
                chunk_len = HK_TTS_CHUNK_MAX_BYTES;
            }
            memcpy(s_chunk_buf, s_work_text + (next - chunk_len), chunk_len);
            s_chunk_buf[chunk_len] = '\0';

            size_t chunk_bytes = 0;
            bool ok = perform_tts_http(my_gen, s_work_cfg, s_chunk_buf, chunk_idx, &chunk_bytes);
            total_bytes += chunk_bytes;
            if (!ok) {
                if (any_ok) {
                    ESP_LOGW(TAG, "TTS chunk %u failed after %u bytes; keeping earlier audio",
                             (unsigned)chunk_idx, (unsigned)total_bytes);
                }
                break;
            }
            any_ok = true;
            chunk_idx++;
            off = next;
        }
        secure_zero(s_chunk_buf, HK_TTS_CHUNK_BUF_BYTES);
        secure_zero(s_work_cfg, sizeof(*s_work_cfg));
        secure_zero(s_work_text, HK_TTS_MAX_TEXT_BYTES + 1);

        set_state_if_gen(my_gen, any_ok ? MUSE_TTS_DONE : MUSE_TTS_FAILED);
    }
}

static void release_unstarted_resources(void)
{
    if (s_worker) {
        return;
    }
    if (s_decode_chunk) {
        hk_psram_free(s_decode_chunk);
        s_decode_chunk = NULL;
    }
    if (s_http_chunk) {
        hk_psram_free(s_http_chunk);
        s_http_chunk = NULL;
    }
    if (s_work_cfg) {
        secure_zero(s_work_cfg, sizeof(*s_work_cfg));
        hk_psram_free(s_work_cfg);
        s_work_cfg = NULL;
    }
    if (s_chunk_buf) {
        secure_zero(s_chunk_buf, HK_TTS_CHUNK_BUF_BYTES);
        hk_psram_free(s_chunk_buf);
        s_chunk_buf = NULL;
    }
    if (s_work_text) {
        hk_psram_free(s_work_text);
        s_work_text = NULL;
    }
    if (s_req_lock) {
        vSemaphoreDelete(s_req_lock);
        s_req_lock = NULL;
    }
    if (s_req_text) {
        hk_psram_free(s_req_text);
        s_req_text = NULL;
    }
    if (s_ring_storage) {
        hk_ring_init(&s_ring, NULL, 0);
        hk_psram_free(s_ring_storage);
        s_ring_storage = NULL;
    }
}
#endif

static bool ensure_resources(void)
{
    if (!s_ring_storage) {
        s_ring_storage = (uint8_t *)hk_psram_alloc(HK_TTS_RING_BYTES);
        if (!s_ring_storage) {
            return false;
        }
        hk_ring_init(&s_ring, s_ring_storage, HK_TTS_RING_BYTES);
    }
    if (!s_req_text) {
        s_req_text = (char *)hk_psram_alloc(HK_TTS_MAX_TEXT_BYTES + 1);
        if (!s_req_text) {
#ifndef HK_HOST_TEST
            release_unstarted_resources();
#endif
            return false;
        }
        s_req_text[0] = '\0';
    }
#ifndef HK_HOST_TEST
    if (!s_req_lock) {
        s_req_lock = xSemaphoreCreateMutex();
        if (!s_req_lock) {
            release_unstarted_resources();
            return false;
        }
    }
    if (!s_work_text) {
        s_work_text = (char *)hk_psram_alloc(HK_TTS_MAX_TEXT_BYTES + 1);
        if (!s_work_text) {
            release_unstarted_resources();
            return false;
        }
        s_work_text[0] = '\0';
    }
    if (!s_chunk_buf) {
        s_chunk_buf = (char *)hk_psram_alloc(HK_TTS_CHUNK_BUF_BYTES);
        if (!s_chunk_buf) {
            release_unstarted_resources();
            return false;
        }
        s_chunk_buf[0] = '\0';
    }
    if (!s_work_cfg) {
        s_work_cfg = (hk_voice_cfg_t *)hk_psram_alloc(sizeof(*s_work_cfg));
        if (!s_work_cfg) {
            release_unstarted_resources();
            return false;
        }
        memset(s_work_cfg, 0, sizeof(*s_work_cfg));
    }
    if (!s_http_chunk) {
        s_http_chunk = (uint8_t *)hk_psram_alloc(HK_TTS_HTTP_CHUNK_BYTES);
        if (!s_http_chunk) {
            release_unstarted_resources();
            return false;
        }
    }
    if (!s_decode_chunk) {
        s_decode_chunk = (uint8_t *)hk_psram_alloc(HK_TTS_DECODE_CHUNK_BYTES);
        if (!s_decode_chunk) {
            release_unstarted_resources();
            return false;
        }
    }
    if (!s_worker) {
        if (xTaskCreateWithCaps(tts_worker_task, "hk_tts", HK_TTS_TASK_STACK,
                                NULL, HK_TTS_TASK_PRIORITY, &s_worker,
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            s_worker = NULL;
            release_unstarted_resources();
            return false;
        }
    }
#endif
    return true;
}

static void hk_tts_cancel(void)
{
    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    uint32_t gen = next_gen(gs_gen(cur));
    atomic_store_explicit(&s_gen_state, pack_gs(gen, MUSE_TTS_IDLE), memory_order_release);
}

static bool hk_tts_start(const char *text)
{
    /* Always invalidate any previous request first (muse_tts.h contract). */
    hk_tts_cancel();

    if (!text || text[0] == '\0') {
        return false;
    }

    hk_voice_cfg_t *cfg = (hk_voice_cfg_t *)hk_psram_alloc(sizeof(*cfg));
    if (!cfg) {
        return false;
    }
    hk_voice_config_get(cfg);
    bool ready = cfg_ready_for_tts(cfg);
    secure_zero(cfg, sizeof(*cfg));
    hk_psram_free(cfg);
    if (!ready) {
        return false;
    }

    char *clean = (char *)hk_psram_alloc(HK_TTS_MAX_TEXT_BYTES + 1);
    if (!clean) {
        return false;
    }
    size_t clean_len = hk_tts_sanitize_text(text, clean, HK_TTS_MAX_TEXT_BYTES + 1);
    if (clean_len == 0 || !ensure_resources()) {
        hk_psram_free(clean);
        return false;
    }

    uint32_t cur = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    uint32_t gen = next_gen(gs_gen(cur));

#ifndef HK_HOST_TEST
    if (xSemaphoreTake(s_req_lock, portMAX_DELAY) != pdTRUE) {
        hk_psram_free(clean);
        return false;
    }
    memcpy(s_req_text, clean, clean_len + 1);
    s_req_gen_slot = gen;
    xSemaphoreGive(s_req_lock);
    hk_psram_free(clean);
    atomic_store_explicit(&s_gen_state, pack_gs(gen, MUSE_TTS_RUNNING), memory_order_release);
    xTaskNotifyGive(s_worker);
#else
    memcpy(s_req_text, clean, clean_len + 1);
    memcpy(s_host_last_text, clean, clean_len + 1);
    s_req_gen_slot = gen;
    s_host_last_gen = gen;
    s_host_dispatch_count++;
    hk_psram_free(clean);
    atomic_store_explicit(&s_gen_state, pack_gs(gen, MUSE_TTS_RUNNING), memory_order_release);
#endif
    return true;
}

static muse_tts_state_t hk_tts_state(void)
{
    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    return gs_state(gs);
}

static size_t hk_tts_read(uint8_t *buf, size_t len)
{
    if (!buf || len == 0 || !s_ring_storage) {
        return 0;
    }
    uint32_t gs = atomic_load_explicit(&s_gen_state, memory_order_acquire);
    if (gs_state(gs) == MUSE_TTS_IDLE) {
        return 0;
    }
    if (atomic_load_explicit(&s_ring_gen, memory_order_acquire) != gs_gen(gs)) {
        return 0;
    }
    return hk_ring_read(&s_ring, buf, len);
}

static const muse_tts_provider_t s_provider = {
    .start = hk_tts_start,
    .read = hk_tts_read,
    .state = hk_tts_state,
    .cancel = hk_tts_cancel,
};

const muse_tts_provider_t *hk_tts_get_provider(void)
{
    return &s_provider;
}

void hk_tts_set_test_playback_cb(bool (*cb)(const char *text))
{
    atomic_store_explicit(&s_test_playback_cb, cb, memory_order_release);
}

bool hk_tts_test_speak(void)
{
    hk_tts_test_playback_cb_t cb = atomic_load_explicit(&s_test_playback_cb, memory_order_acquire);
    if (!cb) {
        return false;
    }
    hk_voice_cfg_t *cfg = (hk_voice_cfg_t *)hk_psram_alloc(sizeof(*cfg));
    if (!cfg) {
        return false;
    }
    hk_voice_config_get(cfg);
    bool ready = cfg_ready_for_tts(cfg);
    bool zh_hk = cfg->ui_zh_hk;
    secure_zero(cfg, sizeof(*cfg));
    hk_psram_free(cfg);
    if (!ready) {
        return false;
    }
    return cb(zh_hk ? HK_TEST_PHRASE_ZH_HK : HK_TEST_PHRASE_EN);
}

#ifdef HK_HOST_TEST
void hk_tts_host_reset(void)
{
    atomic_store_explicit(&s_gen_state, 0, memory_order_release);
    atomic_store_explicit(&s_ring_gen, 0, memory_order_release);
    atomic_store_explicit(&s_test_playback_cb, NULL, memory_order_release);
    s_req_gen_slot = 0;
    s_host_last_gen = 0;
    s_host_dispatch_count = 0;
    s_host_last_text[0] = '\0';
    if (s_ring_storage) {
        hk_ring_reset(&s_ring);
    }
    if (s_req_text) {
        s_req_text[0] = '\0';
    }
}

uint32_t hk_tts_host_last_gen(void)
{
    return s_host_last_gen;
}

const char *hk_tts_host_last_text(void)
{
    return s_host_last_text;
}

unsigned hk_tts_host_dispatch_count(void)
{
    return s_host_dispatch_count;
}

bool hk_tts_host_begin_req(uint32_t gen)
{
    if (!s_ring_storage ||
        gs_gen(atomic_load_explicit(&s_gen_state, memory_order_acquire)) != gen) {
        return false;
    }
    hk_ring_reset(&s_ring);
    atomic_store_explicit(&s_ring_gen, gen, memory_order_release);
    return true;
}

size_t hk_tts_host_push_chunk(uint32_t gen, const uint8_t *data, size_t len)
{
    if (!s_ring_storage ||
        gs_gen(atomic_load_explicit(&s_gen_state, memory_order_acquire)) != gen ||
        atomic_load_explicit(&s_ring_gen, memory_order_acquire) != gen) {
        return 0;
    }
    return hk_ring_write(&s_ring, data, len);
}

void hk_tts_host_finish_req(uint32_t gen, bool ok)
{
    set_state_if_gen(gen, ok ? MUSE_TTS_DONE : MUSE_TTS_FAILED);
}
#endif
