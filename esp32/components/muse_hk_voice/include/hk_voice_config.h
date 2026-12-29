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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_KEY_MAX     512
#define HK_MODEL_MAX    48
#define HK_VOICE_MAX    96
#define HK_REGION_MAX   24
#define HK_URL_MAX     192
#define HK_TONE_MAX     16

#define HK_TTS_SPEED_MIN       70
#define HK_TTS_SPEED_MAX      140
#define HK_TTS_SPEED_DEFAULT  100
#define HK_TTS_PITCH_MIN     (-15)
#define HK_TTS_PITCH_MAX       15
#define HK_TTS_PITCH_DEFAULT    0

typedef enum {
    HK_STT_MUSE = 0,
    HK_STT_GEMINI = 1,
    HK_STT_LOCAL = 2,
} hk_stt_mode_t;

typedef enum {
    HK_TTS_OFF = 0,
    HK_TTS_GEMINI = 1,
    HK_TTS_AZURE = 2,
    HK_TTS_RELAY = 3,
    HK_TTS_MINIMAX = 4,
} hk_tts_mode_t;

typedef struct {
    bool ui_zh_hk;
    hk_stt_mode_t stt_mode;
    char stt_key[HK_KEY_MAX + 1];
    char stt_model[HK_MODEL_MAX + 1];
    char stt_url[HK_URL_MAX + 1];
    hk_tts_mode_t tts_mode;
    char tts_key[HK_KEY_MAX + 1];
    char tts_model[HK_MODEL_MAX + 1];
    char tts_voice[HK_VOICE_MAX + 1];
    char tts_region[HK_REGION_MAX + 1];
    char tts_url[HK_URL_MAX + 1];
    uint8_t tts_speed;
    int8_t tts_pitch;
    char tts_tone[HK_TONE_MAX + 1];
    bool cantonese_hint;
} hk_voice_cfg_t;

typedef struct {
    bool ui_zh_hk;
    hk_stt_mode_t stt_mode;
    bool stt_key_set;
    hk_tts_mode_t tts_mode;
    bool tts_ready;
    char tts_voice[HK_VOICE_MAX + 1];
    char tts_tone[HK_TONE_MAX + 1];
} hk_voice_summary_t;

void hk_voice_config_defaults(hk_voice_cfg_t *out);
bool hk_voice_url_allowed(const char *url);
bool hk_voice_token_safe(const char *s, size_t max_len);
bool hk_voice_tone_allowed(const char *tone);

esp_err_t hk_voice_config_init(void);
void hk_voice_config_get(hk_voice_cfg_t *out);
bool hk_voice_config_get_ui_zh_hk(void);
void hk_voice_config_get_summary(hk_voice_summary_t *out);
void hk_voice_config_set_lang_cb(void (*cb)(bool zh_hk));

esp_err_t hk_voice_config_set_ui_zh_hk(bool zh_hk);
esp_err_t hk_voice_config_set_stt_mode(hk_stt_mode_t mode);
esp_err_t hk_voice_config_set_stt_key(const char *key);
esp_err_t hk_voice_config_set_stt_model(const char *model);
esp_err_t hk_voice_config_set_stt_url(const char *url);
esp_err_t hk_voice_config_set_tts_mode(hk_tts_mode_t mode);
esp_err_t hk_voice_config_set_tts_key(const char *key);
esp_err_t hk_voice_config_set_tts_model(const char *model);
esp_err_t hk_voice_config_set_tts_voice(const char *voice);
esp_err_t hk_voice_config_set_tts_region(const char *region);
esp_err_t hk_voice_config_set_tts_url(const char *url);
esp_err_t hk_voice_config_set_tts_speed(uint8_t speed_pct);
esp_err_t hk_voice_config_set_tts_pitch(int8_t pitch_pct);
esp_err_t hk_voice_config_set_tts_tone(const char *tone);
esp_err_t hk_voice_config_set_hint(bool on);

#ifdef __cplusplus
}
#endif
