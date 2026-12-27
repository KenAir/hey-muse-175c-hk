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

#include "hk_voice.h"

#include "esp_log.h"
#include "sdkconfig.h"

#include "hk_console.h"
#include "hk_stt_gemini.h"
#include "hk_tts_router.h"
#include "hk_voice_config.h"
#include "muse_ble.h"
#include "muse_chat.h"
#if CONFIG_MUSE_UI_LANG_BILINGUAL_HK
#include "muse_lang.h"
#endif
#if !CONFIG_MUSE_UI_FREEINK
#include "muse_settings_ui.h"
#endif
#include "muse_stt.h"
#include "muse_tts.h"

static const char *TAG = "hk_voice";

static const char *tts_mode_label_for(hk_tts_mode_t mode)
{
    switch (mode) {
    case HK_TTS_GEMINI:
        return "Gemini";
    case HK_TTS_AZURE:
        return "Azure";
    case HK_TTS_RELAY:
        return "Relay";
    case HK_TTS_MINIMAX:
        return "MiniMax";
    case HK_TTS_OFF:
    default:
        return "Off";
    }
}

static const char *stt_mode_label_for(hk_stt_mode_t mode)
{
    switch (mode) {
    case HK_STT_GEMINI:
        return "Gemini";
    case HK_STT_LOCAL:
        return "Local AI";
    case HK_STT_MUSE:
    default:
        return "Muse";
    }
}

#if !CONFIG_MUSE_UI_FREEINK
static bool ui_get_zh_hk(void)
{
    return hk_voice_config_get_ui_zh_hk();
}

static void ui_set_zh_hk(bool zh_hk)
{
    esp_err_t err = hk_voice_config_set_ui_zh_hk(zh_hk);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist ui_zh_hk=%d: %d", zh_hk ? 1 : 0, (int)err);
    }
}

static const char *ui_tts_mode_label(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    return tts_mode_label_for(s.tts_mode);
}

static const char *ui_cycle_tts_mode(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    hk_tts_mode_t next;
    switch (s.tts_mode) {
    case HK_TTS_OFF:
        next = HK_TTS_GEMINI;
        break;
    case HK_TTS_GEMINI:
        next = HK_TTS_AZURE;
        break;
    case HK_TTS_AZURE:
        next = HK_TTS_RELAY;
        break;
    case HK_TTS_RELAY:
        next = HK_TTS_MINIMAX;
        break;
    case HK_TTS_MINIMAX:
    default:
        next = HK_TTS_OFF;
        break;
    }
    esp_err_t err = hk_voice_config_set_tts_mode(next);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist tts_mode=%d: %d", (int)next, (int)err);
        return tts_mode_label_for(s.tts_mode);
    }
    return tts_mode_label_for(next);
}

static const char *ui_stt_mode_label(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    return stt_mode_label_for(s.stt_mode);
}

static const char *ui_cycle_stt_mode(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    hk_stt_mode_t next;
    switch (s.stt_mode) {
    case HK_STT_MUSE:
        next = HK_STT_GEMINI;
        break;
    case HK_STT_GEMINI:
        next = HK_STT_LOCAL;
        break;
    case HK_STT_LOCAL:
    default:
        next = HK_STT_MUSE;
        break;
    }
    esp_err_t err = hk_voice_config_set_stt_mode(next);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist stt_mode=%d: %d", (int)next, (int)err);
        return stt_mode_label_for(s.stt_mode);
    }
    return stt_mode_label_for(next);
}

static bool ui_test_voice(void)
{
    return hk_tts_test_speak();
}

static const muse_voice_ui_ops_t s_ui_ops = {
    .get_ui_zh_hk = ui_get_zh_hk,
    .set_ui_zh_hk = ui_set_zh_hk,
    .tts_mode_label = ui_tts_mode_label,
    .cycle_tts_mode = ui_cycle_tts_mode,
    .stt_mode_label = ui_stt_mode_label,
    .cycle_stt_mode = ui_cycle_stt_mode,
    .test_voice = ui_test_voice,
};
#endif /* !CONFIG_MUSE_UI_FREEINK */

void hk_voice_init(void)
{
    esp_err_t err = hk_voice_config_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "hk_voice_config_init returned %d; continuing with defaults", (int)err);
    }

#if CONFIG_MUSE_UI_LANG_BILINGUAL_HK
    muse_lang_set_zh_hk(hk_voice_config_get_ui_zh_hk());
    hk_voice_config_set_lang_cb(muse_lang_set_zh_hk);
#endif

#if CONFIG_MUSE_VOICE_SESSION
    muse_tts_set_provider(hk_tts_get_provider());
    muse_stt_set_provider(hk_stt_get_provider());
    hk_tts_set_test_playback_cb(muse_chat_speak_local);
#endif

    hk_console_set_test_speak_cb(hk_tts_test_speak);
    muse_ble_set_wired_cmd_hook(hk_console_command);

#if !CONFIG_MUSE_UI_FREEINK
    muse_settings_set_voice_ui_ops(&s_ui_ops);
#endif
}
