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

#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "sdkconfig.h"

#include "hk_console.h"
#include "hk_stt_gemini.h"
#include "hk_tts_router.h"
#include "hk_voice_config.h"
#include "hk_voice_presets.h"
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

#if !CONFIG_MUSE_UI_FREEINK
typedef struct {
    const char *id;
    const char *zh_hk;
    const char *en;
} hk_ui_choice_t;

static const hk_ui_choice_t MINIMAX_VOICES[] = {
    { HK_MINIMAX_VOICE_CUTE,    "可愛女孩",   "Cute Girl" },
    { HK_MINIMAX_VOICE_GENTLE,  "溫柔女聲",   "Gentle Lady" },
    { HK_MINIMAX_VOICE_KIND,    "親切女聲",   "Kind Woman" },
    { HK_MINIMAX_VOICE_PLAYFUL, "活潑男聲",   "Playful Man" },
    { HK_MINIMAX_VOICE_HOST_F,  "專業女主持", "Host (F)" },
    { HK_MINIMAX_VOICE_HOST_M,  "專業男主持", "Host (M)" },
};

static const hk_ui_choice_t GEMINI_VOICES[] = {
    { "Aoede",  "Aoede",  "Aoede" },
    { "Zephyr", "Zephyr", "Zephyr" },
    { "Kore",   "Kore",   "Kore" },
    { "Leda",   "Leda",   "Leda" },
    { "Puck",   "Puck",   "Puck" },
    { "Charon", "Charon", "Charon" },
    { "Fenrir", "Fenrir", "Fenrir" },
    { "Orus",   "Orus",   "Orus" },
};

static const hk_ui_choice_t HK_AZURE_VOICES[] = {
    { HK_AZURE_VOICE_FEMALE,   "曉曼女聲", "HiuMaan" },
    { HK_AZURE_VOICE_FEMALE_2, "曉佳女聲", "HiuGaai" },
    { HK_AZURE_VOICE_MALE,     "雲龍男聲", "WanLung" },
};

static const hk_ui_choice_t HK_RELAY_VOICES[] = {
    { HK_AZURE_VOICE_FEMALE_2, "曉佳女聲", "HiuGaai" },
    { HK_AZURE_VOICE_FEMALE,   "曉曼女聲", "HiuMaan" },
    { HK_AZURE_VOICE_MALE,     "雲龍男聲", "WanLung" },
};

static const hk_ui_choice_t TTS_TONES[] = {
    { "neutral",  "自然", "Neutral" },
    { "cheerful", "開心", "Cheerful" },
    { "excited",  "雀躍", "Excited" },
    { "gentle",   "溫柔", "Gentle" },
    { "whisper",  "輕聲", "Whisper" },
};

static const char *tts_mode_label_for(hk_tts_mode_t mode, bool zh_hk)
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
        return zh_hk ? "關閉" : "Off";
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

static char s_voice_custom_label[HK_VOICE_MAX + 1];

static const hk_ui_choice_t *voice_table_for(hk_tts_mode_t mode, size_t *count_out)
{
    switch (mode) {
    case HK_TTS_MINIMAX:
        *count_out = sizeof(MINIMAX_VOICES) / sizeof(MINIMAX_VOICES[0]);
        return MINIMAX_VOICES;
    case HK_TTS_GEMINI:
        *count_out = sizeof(GEMINI_VOICES) / sizeof(GEMINI_VOICES[0]);
        return GEMINI_VOICES;
    case HK_TTS_AZURE:
        *count_out = sizeof(HK_AZURE_VOICES) / sizeof(HK_AZURE_VOICES[0]);
        return HK_AZURE_VOICES;
    case HK_TTS_RELAY:
        *count_out = sizeof(HK_RELAY_VOICES) / sizeof(HK_RELAY_VOICES[0]);
        return HK_RELAY_VOICES;
    case HK_TTS_OFF:
    default:
        *count_out = 0;
        return NULL;
    }
}

static int find_choice(const hk_ui_choice_t *list, size_t count, const char *id)
{
    if (!list || !id || id[0] == '\0') {
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool voice_in_any_preset(const char *id)
{
    return find_choice(MINIMAX_VOICES, sizeof(MINIMAX_VOICES) / sizeof(MINIMAX_VOICES[0]), id) >= 0 ||
           find_choice(GEMINI_VOICES, sizeof(GEMINI_VOICES) / sizeof(GEMINI_VOICES[0]), id) >= 0 ||
           find_choice(HK_AZURE_VOICES, sizeof(HK_AZURE_VOICES) / sizeof(HK_AZURE_VOICES[0]), id) >= 0;
}

static const char *voice_label_for(const hk_voice_summary_t *s)
{
    size_t count = 0;
    const hk_ui_choice_t *list = voice_table_for(s->tts_mode, &count);
    if (!list || count == 0) {
        return s->ui_zh_hk ? "關閉" : "Off";
    }
    int idx = find_choice(list, count, s->tts_voice);
    if (idx >= 0) {
        return s->ui_zh_hk ? list[idx].zh_hk : list[idx].en;
    }
    if (s->tts_voice[0] == '\0' || voice_in_any_preset(s->tts_voice)) {
        return s->ui_zh_hk ? list[0].zh_hk : list[0].en;
    }
    size_t n = strlen(s->tts_voice);
    if (n >= sizeof(s_voice_custom_label)) {
        n = sizeof(s_voice_custom_label) - 1U;
    }
    memcpy(s_voice_custom_label, s->tts_voice, n);
    s_voice_custom_label[n] = '\0';
    return s_voice_custom_label;
}

static const char *tone_label_for(const char *tone, bool zh_hk)
{
    int idx = find_choice(TTS_TONES, sizeof(TTS_TONES) / sizeof(TTS_TONES[0]), tone);
    if (idx < 0) {
        idx = 0;
    }
    return zh_hk ? TTS_TONES[idx].zh_hk : TTS_TONES[idx].en;
}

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
    return tts_mode_label_for(s.tts_mode, s.ui_zh_hk);
}

static const char *ui_cycle_tts_mode(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    hk_tts_mode_t next;
    switch (s.tts_mode) {
    case HK_TTS_OFF:
        next = HK_TTS_MINIMAX;
        break;
    case HK_TTS_MINIMAX:
        next = HK_TTS_GEMINI;
        break;
    case HK_TTS_GEMINI:
        next = HK_TTS_AZURE;
        break;
    case HK_TTS_AZURE:
        next = HK_TTS_RELAY;
        break;
    case HK_TTS_RELAY:
    default:
        next = HK_TTS_OFF;
        break;
    }
    esp_err_t err = hk_voice_config_set_tts_mode(next);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist tts_mode=%d: %d", (int)next, (int)err);
        return tts_mode_label_for(s.tts_mode, s.ui_zh_hk);
    }
    return tts_mode_label_for(next, s.ui_zh_hk);
}

static bool ui_tts_voice_available(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    return s.tts_mode != HK_TTS_OFF;
}

static const char *ui_tts_voice_label(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    return voice_label_for(&s);
}

static const char *ui_cycle_tts_voice(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    size_t count = 0;
    const hk_ui_choice_t *list = voice_table_for(s.tts_mode, &count);
    if (!list || count == 0) {
        return voice_label_for(&s);
    }
    int idx = find_choice(list, count, s.tts_voice);
    size_t next_idx;
    if (idx >= 0) {
        next_idx = ((size_t)idx + 1U) % count;
    } else if (s.tts_voice[0] == '\0' || voice_in_any_preset(s.tts_voice)) {
        next_idx = (count > 1U) ? 1U : 0U;
    } else {
        next_idx = 0U;
    }
    esp_err_t err = hk_voice_config_set_tts_voice(list[next_idx].id);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist tts_voice=%s: %d", list[next_idx].id, (int)err);
        return voice_label_for(&s);
    }
    return s.ui_zh_hk ? list[next_idx].zh_hk : list[next_idx].en;
}

static bool ui_tts_tone_available(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    return s.tts_mode == HK_TTS_MINIMAX || s.tts_mode == HK_TTS_GEMINI;
}

static const char *ui_tts_tone_label(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    return tone_label_for(s.tts_tone, s.ui_zh_hk);
}

static const char *ui_cycle_tts_tone(void)
{
    hk_voice_summary_t s;
    hk_voice_config_get_summary(&s);
    size_t count = sizeof(TTS_TONES) / sizeof(TTS_TONES[0]);
    int idx = find_choice(TTS_TONES, count, s.tts_tone);
    size_t next_idx = (idx >= 0) ? ((size_t)idx + 1U) % count : 1U;
    esp_err_t err = hk_voice_config_set_tts_tone(TTS_TONES[next_idx].id);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist tts_tone=%s: %d", TTS_TONES[next_idx].id, (int)err);
        return tone_label_for(s.tts_tone, s.ui_zh_hk);
    }
    return s.ui_zh_hk ? TTS_TONES[next_idx].zh_hk : TTS_TONES[next_idx].en;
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
    .tts_voice_label = ui_tts_voice_label,
    .cycle_tts_voice = ui_cycle_tts_voice,
    .tts_voice_available = ui_tts_voice_available,
    .tts_tone_label = ui_tts_tone_label,
    .cycle_tts_tone = ui_cycle_tts_tone,
    .tts_tone_available = ui_tts_tone_available,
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
