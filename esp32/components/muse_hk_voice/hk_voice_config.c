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

#include "hk_voice_config.h"
#include "hk_voice_presets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#ifndef HK_HOST_TEST
#include "esp_heap_caps.h"
#endif

_Static_assert(HK_KEY_MAX >= HK_URL_MAX, "hk_voice_config_init tmp buffer must fit URLs");
_Static_assert(HK_KEY_MAX >= HK_VOICE_MAX, "hk_voice_config_init tmp buffer must fit voice IDs");
_Static_assert(HK_KEY_MAX >= HK_MODEL_MAX, "hk_voice_config_init tmp buffer must fit model names");

static const char *TAG = "hk_voice_cfg";
static const char *NVS_NS = "hk_voice";

static const char *KEY_UI_ZH_HK = "ui_zh_hk";
static const char *KEY_STT_MODE = "stt_mode";
static const char *KEY_STT_KEY = "stt_key";
static const char *KEY_STT_MODEL = "stt_model";
static const char *KEY_STT_URL = "stt_url";
static const char *KEY_TTS_MODE = "tts_mode";
static const char *KEY_TTS_KEY = "tts_key";
static const char *KEY_TTS_MODEL = "tts_model";
static const char *KEY_TTS_VOICE = "tts_voice";
static const char *KEY_TTS_REGION = "tts_region";
static const char *KEY_TTS_URL = "tts_url";
static const char *KEY_TTS_SPEED = "tts_spd";
static const char *KEY_TTS_PITCH = "tts_pit";
static const char *KEY_TTS_TONE = "tts_ton";
static const char *KEY_HINT = "hint";

/* Stored as biased uint8_t (pitch + 100 -> 85..115) for strict ISO C11
 * portability and compatibility with nvs_get_u8/nvs_set_u8. */
#define HK_TTS_PITCH_NVS_BIAS 100

static SemaphoreHandle_t s_lock;
static hk_voice_cfg_t s_cfg;
static bool s_inited;
static void (*s_lang_cb)(bool zh_hk);

static void *hk_alloc(size_t n)
{
#ifndef HK_HOST_TEST
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n);
#endif
}

static void hk_free(void *p)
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

static void secure_zero(void *p, size_t n)
{
    volatile unsigned char *vp = (volatile unsigned char *)p;
    while (n--) {
        *vp++ = 0;
    }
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

static bool region_valid(const char *s)
{
    if (!s) {
        return false;
    }
    for (size_t i = 0;; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\0') {
            return true;
        }
        if (i >= HK_REGION_MAX) {
            return false;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
}

static bool parse_port(const char *p, size_t len)
{
    if (len == 0 || len > 5) {
        return false;
    }
    if (p[0] == '0') {
        return false;
    }
    unsigned long port = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < '0' || c > '9') {
            return false;
        }
        port = port * 10UL + (unsigned long)(c - '0');
    }
    return port >= 1UL && port <= 65535UL;
}

static bool parse_ipv4_prefix(const char *s, size_t auth_len, unsigned int octets[4])
{
    size_t pos = 0;
    for (int part = 0; part < 4; part++) {
        if (pos >= auth_len) {
            return false;
        }
        size_t start = pos;
        unsigned int val = 0;
        while (pos < auth_len && s[pos] >= '0' && s[pos] <= '9') {
            val = val * 10U + (unsigned int)(s[pos] - '0');
            if (val > 255U) {
                return false;
            }
            pos++;
        }
        size_t digits = pos - start;
        if (digits == 0 || digits > 3) {
            return false;
        }
        if (digits > 1 && s[start] == '0') {
            return false;
        }
        octets[part] = val;
        if (part < 3) {
            if (pos >= auth_len || s[pos] != '.') {
                return false;
            }
            pos++;
        }
    }
    if (pos == auth_len) {
        return true;
    }
    if (s[pos] == ':') {
        return parse_port(s + pos + 1, auth_len - pos - 1);
    }
    return false;
}

static bool https_authority_valid(const char *auth, size_t auth_len)
{
    if (auth_len == 0) {
        return false;
    }
    for (size_t i = 0; i < auth_len; i++) {
        if (auth[i] == '@' || auth[i] == '\\') {
            return false;
        }
    }
    if (auth[0] == '[') {
        const char *close = memchr(auth, ']', auth_len);
        if (!close || close == auth + 1) {
            return false;
        }
        size_t after = (size_t)(close - auth) + 1;
        if (after == auth_len) {
            return true;
        }
        if (auth[after] == ':') {
            return parse_port(auth + after + 1, auth_len - after - 1);
        }
        return false;
    }
    const char *colon = memchr(auth, ':', auth_len);
    if (!colon) {
        return true;
    }
    size_t host_len = (size_t)(colon - auth);
    if (host_len == 0) {
        return false;
    }
    return parse_port(colon + 1, auth_len - host_len - 1);
}

static bool is_private_ipv4(const unsigned int octets[4])
{
    if (octets[0] == 10U) {
        return true;
    }
    if (octets[0] == 192U && octets[1] == 168U) {
        return true;
    }
    if (octets[0] == 172U && octets[1] >= 16U && octets[1] <= 31U) {
        return true;
    }
    if (octets[0] == 127U && octets[1] == 0U && octets[2] == 0U && octets[3] == 1U) {
        return true;
    }
    return false;
}

static size_t authority_length(const char *auth)
{
    size_t len = 0;
    while (auth[len] != '\0' && auth[len] != '/' && auth[len] != '?' && auth[len] != '#') {
        len++;
    }
    return len;
}

void hk_voice_config_defaults(hk_voice_cfg_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->ui_zh_hk = true;
    out->stt_mode = HK_STT_MUSE;
    copy_str(out->stt_model, sizeof(out->stt_model), HK_STT_DEFAULT_MODEL);
    out->stt_url[0] = '\0';
    out->tts_mode = HK_TTS_GEMINI;
    copy_str(out->tts_model, sizeof(out->tts_model), HK_GEMINI_TTS_DEFAULT_MODEL);
    copy_str(out->tts_voice, sizeof(out->tts_voice), HK_GEMINI_TTS_DEFAULT_VOICE);
    copy_str(out->tts_region, sizeof(out->tts_region), HK_AZURE_DEFAULT_REGION);
    out->tts_url[0] = '\0';
    out->tts_speed = HK_TTS_SPEED_DEFAULT;
    out->tts_pitch = HK_TTS_PITCH_DEFAULT;
    copy_str(out->tts_tone, sizeof(out->tts_tone), HK_TTS_DEFAULT_TONE);
    out->cantonese_hint = true;
}

bool hk_voice_tone_allowed(const char *tone)
{
    if (!tone) {
        return false;
    }
    return strcmp(tone, "neutral") == 0 ||
           strcmp(tone, "cheerful") == 0 ||
           strcmp(tone, "excited") == 0 ||
           strcmp(tone, "gentle") == 0 ||
           strcmp(tone, "whisper") == 0;
}

bool hk_voice_token_safe(const char *s, size_t max_len)
{
    if (!s) {
        return false;
    }
    for (size_t i = 0;; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\0') {
            return true;
        }
        if (i >= max_len || c < 0x20U || c == 0x7FU) {
            return false;
        }
    }
}

bool hk_voice_url_allowed(const char *url)
{
    if (!url) {
        return false;
    }
    if (url[0] == '\0') {
        return true;
    }
    size_t len = 0;
    for (;;) {
        unsigned char c = (unsigned char)url[len];
        if (c == '\0') {
            break;
        }
        if (len >= HK_URL_MAX || c <= 0x20U || c == 0x7FU) {
            return false;
        }
        len++;
    }
    if (strncmp(url, "https://", 8) == 0) {
        const char *auth = url + 8;
        return https_authority_valid(auth, authority_length(auth));
    }
    if (strncmp(url, "http://", 7) == 0) {
        const char *auth = url + 7;
        size_t auth_len = authority_length(auth);
        for (size_t i = 0; i < auth_len; i++) {
            if (auth[i] == '@' || auth[i] == '\\') {
                return false;
            }
        }
        unsigned int octets[4] = {0, 0, 0, 0};
        if (!parse_ipv4_prefix(auth, auth_len, octets)) {
            return false;
        }
        return is_private_ipv4(octets);
    }
    return false;
}

static bool lock_take(void)
{
    if (!s_lock) {
        return false;
    }
    return xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE;
}

static void lock_give(void)
{
    if (s_lock) {
        (void)xSemaphoreGive(s_lock);
    }
}

static void nvs_load_u8(nvs_handle_t h, const char *key, uint8_t *out, bool *loaded)
{
    uint8_t val = 0;
    esp_err_t err = nvs_get_u8(h, key, &val);
    if (err == ESP_OK) {
        *out = val;
        *loaded = true;
    } else {
        *loaded = false;
    }
}

static bool nvs_load_str(nvs_handle_t h, const char *key, char *buf, size_t cap)
{
    size_t len = cap;
    esp_err_t err = nvs_get_str(h, key, buf, &len);
    if (err != ESP_OK || len == 0 || len > cap) {
        return false;
    }
    buf[cap - 1] = '\0';
    return true;
}

static esp_err_t nvs_save_u8(const char *key, uint8_t val)
{
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, key, val);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t nvs_save_str(const char *key, const char *val)
{
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, key, val);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static const char *normalize_voice_id(const char *voice)
{
    if (!voice) {
        return NULL;
    }
    if (strcmp(voice, "Cantonese_ProfessionalHost（F）") == 0 ||
        strcmp(voice, "Cantonese_ProfessionalHost (F)") == 0 ||
        strcmp(voice, "Cantonese_ProfessionalHost(F)") == 0) {
        return HK_MINIMAX_VOICE_HOST_F;
    }
    if (strcmp(voice, "Cantonese_ProfessionalHost（M）") == 0 ||
        strcmp(voice, "Cantonese_ProfessionalHost (M)") == 0 ||
        strcmp(voice, "Cantonese_ProfessionalHost(M)") == 0) {
        return HK_MINIMAX_VOICE_HOST_M;
    }
    return voice;
}

esp_err_t hk_voice_config_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (!lock_take()) {
        return ESP_FAIL;
    }

    hk_voice_cfg_t *cfg = (hk_voice_cfg_t *)hk_alloc(sizeof(*cfg));
    if (!cfg) {
        lock_give();
        return ESP_ERR_NO_MEM;
    }
    hk_voice_config_defaults(cfg);

    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        uint8_t u8 = 0;
        bool ok = false;
        char *tmp = (char *)hk_alloc(HK_KEY_MAX + 1);
        if (!tmp) {
            nvs_close(h);
            secure_zero(cfg, sizeof(*cfg));
            hk_free(cfg);
            lock_give();
            return ESP_ERR_NO_MEM;
        }

        nvs_load_u8(h, KEY_UI_ZH_HK, &u8, &ok);
        if (ok) {
            cfg->ui_zh_hk = (u8 != 0);
        }

        nvs_load_u8(h, KEY_STT_MODE, &u8, &ok);
        if (ok && u8 <= HK_STT_LOCAL) {
            cfg->stt_mode = (hk_stt_mode_t)u8;
        }

        if (nvs_load_str(h, KEY_STT_KEY, tmp, HK_KEY_MAX + 1) && hk_voice_token_safe(tmp, HK_KEY_MAX)) {
            copy_str(cfg->stt_key, sizeof(cfg->stt_key), tmp);
        }

        if (nvs_load_str(h, KEY_STT_MODEL, tmp, HK_MODEL_MAX + 1) && tmp[0] != '\0' &&
            hk_voice_token_safe(tmp, HK_MODEL_MAX)) {
            copy_str(cfg->stt_model, sizeof(cfg->stt_model), tmp);
        }

        if (nvs_load_str(h, KEY_STT_URL, tmp, HK_URL_MAX + 1) && hk_voice_url_allowed(tmp)) {
            copy_str(cfg->stt_url, sizeof(cfg->stt_url), tmp);
        }

        nvs_load_u8(h, KEY_TTS_MODE, &u8, &ok);
        if (ok && u8 <= HK_TTS_MINIMAX) {
            cfg->tts_mode = (hk_tts_mode_t)u8;
        }

        if (nvs_load_str(h, KEY_TTS_KEY, tmp, HK_KEY_MAX + 1) && hk_voice_token_safe(tmp, HK_KEY_MAX)) {
            copy_str(cfg->tts_key, sizeof(cfg->tts_key), tmp);
        }

        if (nvs_load_str(h, KEY_TTS_MODEL, tmp, HK_MODEL_MAX + 1) && hk_voice_token_safe(tmp, HK_MODEL_MAX)) {
            copy_str(cfg->tts_model, sizeof(cfg->tts_model), tmp);
        }

        if (nvs_load_str(h, KEY_TTS_VOICE, tmp, HK_VOICE_MAX + 1) && hk_voice_token_safe(tmp, HK_VOICE_MAX)) {
            copy_str(cfg->tts_voice, sizeof(cfg->tts_voice), normalize_voice_id(tmp));
        }

        if (nvs_load_str(h, KEY_TTS_REGION, tmp, HK_REGION_MAX + 1) && region_valid(tmp)) {
            copy_str(cfg->tts_region, sizeof(cfg->tts_region), tmp);
        }

        if (nvs_load_str(h, KEY_TTS_URL, tmp, HK_URL_MAX + 1) && hk_voice_url_allowed(tmp)) {
            copy_str(cfg->tts_url, sizeof(cfg->tts_url), tmp);
        }

        nvs_load_u8(h, KEY_TTS_SPEED, &u8, &ok);
        if (ok && u8 >= HK_TTS_SPEED_MIN && u8 <= HK_TTS_SPEED_MAX) {
            cfg->tts_speed = u8;
        }

        nvs_load_u8(h, KEY_TTS_PITCH, &u8, &ok);
        if (ok && u8 >= (uint8_t)(HK_TTS_PITCH_MIN + HK_TTS_PITCH_NVS_BIAS) &&
            u8 <= (uint8_t)(HK_TTS_PITCH_MAX + HK_TTS_PITCH_NVS_BIAS)) {
            cfg->tts_pitch = (int8_t)((int)u8 - HK_TTS_PITCH_NVS_BIAS);
        }

        if (nvs_load_str(h, KEY_TTS_TONE, tmp, HK_TONE_MAX + 1) && hk_voice_tone_allowed(tmp)) {
            copy_str(cfg->tts_tone, sizeof(cfg->tts_tone), tmp);
        }

        nvs_load_u8(h, KEY_HINT, &u8, &ok);
        if (ok) {
            cfg->cantonese_hint = (u8 != 0);
        }

        secure_zero(tmp, HK_KEY_MAX + 1);
        hk_free(tmp);
        nvs_close(h);
        err = ESP_OK;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    } else {
        ESP_LOGW(TAG, "nvs_open(%s) failed: %d; using defaults", NVS_NS, (int)err);
    }

    s_cfg = *cfg;
    secure_zero(cfg, sizeof(*cfg));
    hk_free(cfg);
    s_inited = true;
    lock_give();
    return err;
}

void hk_voice_config_get(hk_voice_cfg_t *out)
{
    if (!out) {
        return;
    }
    if (!lock_take()) {
        hk_voice_config_defaults(out);
        return;
    }
    if (s_inited) {
        *out = s_cfg;
    } else {
        hk_voice_config_defaults(out);
    }
    lock_give();
}

static bool cfg_tts_ready_locked(const hk_voice_cfg_t *cfg)
{
    switch (cfg->tts_mode) {
    case HK_TTS_GEMINI:
    case HK_TTS_MINIMAX:
        return cfg->tts_key[0] != '\0';
    case HK_TTS_AZURE: {
        const char *region = cfg->tts_region[0] ? cfg->tts_region : HK_AZURE_DEFAULT_REGION;
        return cfg->tts_key[0] != '\0' && region_valid(region);
    }
    case HK_TTS_RELAY:
        return cfg->tts_url[0] != '\0' && hk_voice_url_allowed(cfg->tts_url);
    case HK_TTS_OFF:
    default:
        return false;
    }
}

bool hk_voice_config_get_ui_zh_hk(void)
{
    bool zh_hk = true;
    if (lock_take()) {
        zh_hk = s_inited ? s_cfg.ui_zh_hk : true;
        lock_give();
    }
    return zh_hk;
}

void hk_voice_config_get_summary(hk_voice_summary_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->ui_zh_hk = true;
    out->stt_mode = HK_STT_MUSE;
    out->stt_key_set = false;
    out->tts_mode = HK_TTS_GEMINI;
    out->tts_ready = false;
    copy_str(out->tts_voice, sizeof(out->tts_voice), HK_GEMINI_TTS_DEFAULT_VOICE);
    copy_str(out->tts_tone, sizeof(out->tts_tone), HK_TTS_DEFAULT_TONE);
    if (!lock_take()) {
        return;
    }
    if (s_inited) {
        out->ui_zh_hk = s_cfg.ui_zh_hk;
        out->stt_mode = s_cfg.stt_mode;
        out->stt_key_set = s_cfg.stt_key[0] != '\0';
        out->tts_mode = s_cfg.tts_mode;
        out->tts_ready = cfg_tts_ready_locked(&s_cfg);
        copy_str(out->tts_voice, sizeof(out->tts_voice), s_cfg.tts_voice);
        copy_str(out->tts_tone, sizeof(out->tts_tone), s_cfg.tts_tone);
    }
    lock_give();
}

void hk_voice_config_set_lang_cb(void (*cb)(bool zh_hk))
{
    if (s_lock && lock_take()) {
        s_lang_cb = cb;
        lock_give();
    } else {
        s_lang_cb = cb;
    }
}

static esp_err_t set_str_field(const char *nvs_key, char *dst, size_t cap, const char *val,
                               size_t max_len, bool require_non_empty)
{
    if (!hk_voice_token_safe(val, max_len)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (require_non_empty && val[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_str(nvs_key, val);
    if (err == ESP_OK) {
        copy_str(dst, cap, val);
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_ui_zh_hk(bool zh_hk)
{
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_u8(KEY_UI_ZH_HK, zh_hk ? 1U : 0U);
    void (*cb)(bool) = NULL;
    if (err == ESP_OK) {
        s_cfg.ui_zh_hk = zh_hk;
        cb = s_lang_cb;
    }
    lock_give();
    if (cb) {
        cb(zh_hk);
    }
    return err;
}

esp_err_t hk_voice_config_set_stt_mode(hk_stt_mode_t mode)
{
    if ((int)mode < HK_STT_MUSE || (int)mode > HK_STT_LOCAL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_u8(KEY_STT_MODE, (uint8_t)mode);
    if (err == ESP_OK) {
        s_cfg.stt_mode = mode;
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_stt_key(const char *key)
{
    return set_str_field(KEY_STT_KEY, s_cfg.stt_key, sizeof(s_cfg.stt_key), key, HK_KEY_MAX, false);
}

esp_err_t hk_voice_config_set_stt_model(const char *model)
{
    return set_str_field(KEY_STT_MODEL, s_cfg.stt_model, sizeof(s_cfg.stt_model), model, HK_MODEL_MAX, true);
}

esp_err_t hk_voice_config_set_stt_url(const char *url)
{
    if (!hk_voice_url_allowed(url)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_str(KEY_STT_URL, url);
    if (err == ESP_OK) {
        copy_str(s_cfg.stt_url, sizeof(s_cfg.stt_url), url);
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_tts_mode(hk_tts_mode_t mode)
{
    if ((int)mode < HK_TTS_OFF || (int)mode > HK_TTS_MINIMAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_u8(KEY_TTS_MODE, (uint8_t)mode);
    if (err == ESP_OK) {
        s_cfg.tts_mode = mode;
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_tts_key(const char *key)
{
    return set_str_field(KEY_TTS_KEY, s_cfg.tts_key, sizeof(s_cfg.tts_key), key, HK_KEY_MAX, false);
}

esp_err_t hk_voice_config_set_tts_model(const char *model)
{
    return set_str_field(KEY_TTS_MODEL, s_cfg.tts_model, sizeof(s_cfg.tts_model), model, HK_MODEL_MAX, false);
}

esp_err_t hk_voice_config_set_tts_voice(const char *voice)
{
    return set_str_field(KEY_TTS_VOICE, s_cfg.tts_voice, sizeof(s_cfg.tts_voice),
                         normalize_voice_id(voice), HK_VOICE_MAX, false);
}

esp_err_t hk_voice_config_set_tts_region(const char *region)
{
    if (!region_valid(region)) {
        return ESP_ERR_INVALID_ARG;
    }
    return set_str_field(KEY_TTS_REGION, s_cfg.tts_region, sizeof(s_cfg.tts_region), region, HK_REGION_MAX, false);
}

esp_err_t hk_voice_config_set_tts_url(const char *url)
{
    if (!hk_voice_url_allowed(url)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_str(KEY_TTS_URL, url);
    if (err == ESP_OK) {
        copy_str(s_cfg.tts_url, sizeof(s_cfg.tts_url), url);
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_tts_speed(uint8_t speed_pct)
{
    if (speed_pct < HK_TTS_SPEED_MIN || speed_pct > HK_TTS_SPEED_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_u8(KEY_TTS_SPEED, speed_pct);
    if (err == ESP_OK) {
        s_cfg.tts_speed = speed_pct;
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_tts_pitch(int8_t pitch_pct)
{
    if (pitch_pct < HK_TTS_PITCH_MIN || pitch_pct > HK_TTS_PITCH_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t raw = (uint8_t)((int)pitch_pct + HK_TTS_PITCH_NVS_BIAS);
    esp_err_t err = nvs_save_u8(KEY_TTS_PITCH, raw);
    if (err == ESP_OK) {
        s_cfg.tts_pitch = pitch_pct;
    }
    lock_give();
    return err;
}

esp_err_t hk_voice_config_set_tts_tone(const char *tone)
{
    if (!hk_voice_tone_allowed(tone)) {
        return ESP_ERR_INVALID_ARG;
    }
    return set_str_field(KEY_TTS_TONE, s_cfg.tts_tone, sizeof(s_cfg.tts_tone), tone, HK_TONE_MAX, true);
}

esp_err_t hk_voice_config_set_hint(bool on)
{
    if (!lock_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        lock_give();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_save_u8(KEY_HINT, on ? 1U : 0U);
    if (err == ESP_OK) {
        s_cfg.cantonese_hint = on;
    }
    lock_give();
    return err;
}
