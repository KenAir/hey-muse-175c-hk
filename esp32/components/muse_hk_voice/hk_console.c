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

#include "hk_console.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#ifndef HK_HOST_TEST
#include "muse_console.h"
#endif

static bool (*s_test_speak_cb)(void);
static bool (*s_write_cb)(const void *buf, size_t n);

static const char *stt_mode_name(hk_stt_mode_t mode)
{
    return mode == HK_STT_GEMINI ? "gemini" : "muse";
}

static const char *tts_mode_name(hk_tts_mode_t mode)
{
    switch (mode) {
    case HK_TTS_FISH:
        return "fish";
    case HK_TTS_AZURE:
        return "azure";
    case HK_TTS_RELAY:
        return "relay";
    case HK_TTS_OFF:
    default:
        return "off";
    }
}

static const char *map_err(esp_err_t err)
{
    if (err == ESP_OK) {
        return "ok";
    }
    if (err == ESP_ERR_INVALID_ARG) {
        return "error: bad value";
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return "error: not initialized";
    }
    return "error: nvs write failed";
}

static bool write_console(const void *buf, size_t n)
{
    if (s_write_cb) {
        return s_write_cb(buf, n);
    }
#ifndef HK_HOST_TEST
    return muse_console_write(buf, n);
#else
    (void)buf;
    (void)n;
    return false;
#endif
}

void hk_console_set_test_speak_cb(bool (*cb)(void))
{
    s_test_speak_cb = cb;
}

void hk_console_set_write_cb(bool (*cb)(const void *buf, size_t n))
{
    s_write_cb = cb;
}

void hk_console_format_status(const hk_voice_cfg_t *cfg, char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return;
    }
    buf[0] = '\0';
    if (!cfg) {
        return;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        snprintf(buf, cap, "@voice {\"error\":\"oom\"}\n");
        return;
    }

    bool ok = cJSON_AddStringToObject(root, "ui_lang", cfg->ui_zh_hk ? "zh_hk" : "en") != NULL &&
              cJSON_AddStringToObject(root, "stt", stt_mode_name(cfg->stt_mode)) != NULL &&
              cJSON_AddBoolToObject(root, "stt_key_set", cfg->stt_key[0] != '\0') != NULL &&
              cJSON_AddStringToObject(root, "stt_model", cfg->stt_model) != NULL &&
              cJSON_AddStringToObject(root, "tts", tts_mode_name(cfg->tts_mode)) != NULL &&
              cJSON_AddBoolToObject(root, "tts_key_set", cfg->tts_key[0] != '\0') != NULL &&
              cJSON_AddStringToObject(root, "tts_model", cfg->tts_model) != NULL &&
              cJSON_AddStringToObject(root, "tts_voice", cfg->tts_voice) != NULL &&
              cJSON_AddStringToObject(root, "tts_region", cfg->tts_region) != NULL &&
              cJSON_AddStringToObject(root, "tts_url", cfg->tts_url) != NULL &&
              cJSON_AddBoolToObject(root, "hint", cfg->cantonese_hint) != NULL;

    char *json = ok ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    if (!json) {
        snprintf(buf, cap, "@voice {\"error\":\"oom\"}\n");
        return;
    }

    snprintf(buf, cap, "@voice %s\n", json);
    cJSON_free(json);
}

bool hk_console_command(const char *cmd, const char *val, const char **res_out)
{
    if (!cmd) {
        return false;
    }

    const char *res = "ok";

    if (strcmp(cmd, "ui_lang") == 0) {
        if (!val) {
            res = "error: bad value";
        } else if (strcmp(val, "zh_hk") == 0) {
            res = map_err(hk_voice_config_set_ui_zh_hk(true));
        } else if (strcmp(val, "en") == 0) {
            res = map_err(hk_voice_config_set_ui_zh_hk(false));
        } else {
            res = "error: bad value";
        }
    } else if (strcmp(cmd, "voice.status") == 0) {
        hk_voice_cfg_t cfg;
        char line[1024];
        hk_voice_config_get(&cfg);
        hk_console_format_status(&cfg, line, sizeof(line));
        res = write_console(line, strlen(line)) ? "ok" : "error: console write failed";
    } else if (strcmp(cmd, "voice.stt") == 0) {
        if (!val) {
            res = "error: bad value";
        } else if (strcmp(val, "gemini") == 0) {
            res = map_err(hk_voice_config_set_stt_mode(HK_STT_GEMINI));
        } else if (strcmp(val, "muse") == 0) {
            res = map_err(hk_voice_config_set_stt_mode(HK_STT_MUSE));
        } else {
            res = "error: bad value";
        }
    } else if (strcmp(cmd, "voice.stt_key") == 0) {
        res = val ? map_err(hk_voice_config_set_stt_key(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.stt_model") == 0) {
        res = val ? map_err(hk_voice_config_set_stt_model(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.tts") == 0) {
        if (!val) {
            res = "error: bad value";
        } else if (strcmp(val, "fish") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_FISH));
        } else if (strcmp(val, "azure") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_AZURE));
        } else if (strcmp(val, "relay") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_RELAY));
        } else if (strcmp(val, "off") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_OFF));
        } else {
            res = "error: bad value";
        }
    } else if (strcmp(cmd, "voice.tts_key") == 0) {
        res = val ? map_err(hk_voice_config_set_tts_key(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.tts_model") == 0) {
        res = val ? map_err(hk_voice_config_set_tts_model(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.tts_voice") == 0) {
        res = val ? map_err(hk_voice_config_set_tts_voice(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.tts_region") == 0) {
        res = val ? map_err(hk_voice_config_set_tts_region(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.tts_url") == 0) {
        res = val ? map_err(hk_voice_config_set_tts_url(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.hint") == 0) {
        if (!val) {
            res = "error: bad value";
        } else if (strcmp(val, "1") == 0) {
            res = map_err(hk_voice_config_set_hint(true));
        } else if (strcmp(val, "0") == 0) {
            res = map_err(hk_voice_config_set_hint(false));
        } else {
            res = "error: bad value";
        }
    } else if (strcmp(cmd, "voice.test") == 0) {
        if (!s_test_speak_cb) {
            res = "error: test speak unavailable";
        } else {
            res = s_test_speak_cb() ? "ok" : "error: busy or not ready";
        }
    } else {
        return false;
    }

    if (res_out) {
        *res_out = res;
    }
    return true;
}
