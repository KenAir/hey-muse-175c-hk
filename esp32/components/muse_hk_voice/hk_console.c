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
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#ifndef HK_HOST_TEST
#include "esp_heap_caps.h"
#endif

static bool (*s_test_speak_cb)(void);
static bool (*s_write_cb)(const void *buf, size_t n);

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

static const char *stt_mode_name(hk_stt_mode_t mode)
{
    switch (mode) {
    case HK_STT_GEMINI:
        return "gemini";
    case HK_STT_LOCAL:
        return "local";
    case HK_STT_MUSE:
    default:
        return "muse";
    }
}

static const char *tts_mode_name(hk_tts_mode_t mode)
{
    switch (mode) {
    case HK_TTS_GEMINI:
        return "gemini";
    case HK_TTS_AZURE:
        return "azure";
    case HK_TTS_RELAY:
        return "relay";
    case HK_TTS_MINIMAX:
        return "minimax";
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
    /* Write through stdout VFS (matching muse_input.c's @... replies):
     * acquires the stdout lock so ESP_LOG cannot split the JSON line, and
     * streams past the 256-byte USB Serial/JTAG single-call TX ring cap
     * once @voice JSON exceeds 256 bytes. */
    if (n == 0) {
        return true;
    }
    return fwrite(buf, 1, n, stdout) == n && fflush(stdout) == 0;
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

static bool parse_int_strict(const char *s, int min_v, int max_v, bool allow_minus, int *out)
{
    if (!s || s[0] == '\0' || !out) {
        return false;
    }
    bool neg = false;
    size_t i = 0;
    if (s[i] == '+') {
        i++;
    } else if (s[i] == '-') {
        if (!allow_minus) {
            return false;
        }
        neg = true;
        i++;
    }
    if (s[i] == '\0') {
        return false;
    }
    int acc = 0;
    for (; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < '0' || c > '9') {
            return false;
        }
        int d = (int)(c - '0');
        if (acc > 100000) {
            return false;
        }
        acc = acc * 10 + d;
    }
    int val = neg ? -acc : acc;
    if (val < min_v || val > max_v) {
        return false;
    }
    *out = val;
    return true;
}

static char *status_json_alloc(const hk_voice_cfg_t *cfg)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }

    const char *tone = cfg->tts_tone[0] != '\0' ? cfg->tts_tone : "neutral";
    bool ok = cJSON_AddStringToObject(root, "ui_lang", cfg->ui_zh_hk ? "zh_hk" : "en") != NULL &&
              cJSON_AddStringToObject(root, "stt", stt_mode_name(cfg->stt_mode)) != NULL &&
              cJSON_AddBoolToObject(root, "stt_key_set", cfg->stt_key[0] != '\0') != NULL &&
              cJSON_AddStringToObject(root, "stt_model", cfg->stt_model) != NULL &&
              cJSON_AddStringToObject(root, "stt_url", cfg->stt_url) != NULL &&
              cJSON_AddStringToObject(root, "tts", tts_mode_name(cfg->tts_mode)) != NULL &&
              cJSON_AddBoolToObject(root, "tts_key_set", cfg->tts_key[0] != '\0') != NULL &&
              cJSON_AddStringToObject(root, "tts_model", cfg->tts_model) != NULL &&
              cJSON_AddStringToObject(root, "tts_voice", cfg->tts_voice) != NULL &&
              cJSON_AddStringToObject(root, "tts_region", cfg->tts_region) != NULL &&
              cJSON_AddStringToObject(root, "tts_url", cfg->tts_url) != NULL &&
              cJSON_AddNumberToObject(root, "tts_speed", cfg->tts_speed) != NULL &&
              cJSON_AddNumberToObject(root, "tts_pitch", cfg->tts_pitch) != NULL &&
              cJSON_AddStringToObject(root, "tts_tone", tone) != NULL &&
              cJSON_AddBoolToObject(root, "hint", cfg->cantonese_hint) != NULL;

    char *json = ok ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    return json;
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

    char *json = status_json_alloc(cfg);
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
        hk_voice_cfg_t *cfg = hk_alloc(sizeof(*cfg));
        if (!cfg) {
            res = "error: out of memory";
        } else {
            hk_voice_config_get(cfg);
            char *json = status_json_alloc(cfg);
            secure_zero(cfg, sizeof(*cfg));
            hk_free(cfg);
            if (!json) {
                res = "error: out of memory";
            } else {
                size_t json_len = strlen(json);
                size_t line_len = 7 + json_len + 1; /* "@voice " + json + "\n" */
                char *line = hk_alloc(line_len + 1);
                if (!line) {
                    cJSON_free(json);
                    res = "error: out of memory";
                } else {
                    memcpy(line, "@voice ", 7);
                    memcpy(line + 7, json, json_len);
                    line[7 + json_len] = '\n';
                    line[line_len] = '\0';
                    cJSON_free(json);
                    res = write_console(line, line_len) ? "ok" : "error: console write failed";
                    hk_free(line);
                }
            }
        }
    } else if (strcmp(cmd, "voice.stt") == 0) {
        if (!val) {
            res = "error: bad value";
        } else if (strcmp(val, "gemini") == 0) {
            res = map_err(hk_voice_config_set_stt_mode(HK_STT_GEMINI));
        } else if (strcmp(val, "local") == 0) {
            res = map_err(hk_voice_config_set_stt_mode(HK_STT_LOCAL));
        } else if (strcmp(val, "muse") == 0) {
            res = map_err(hk_voice_config_set_stt_mode(HK_STT_MUSE));
        } else {
            res = "error: bad value";
        }
    } else if (strcmp(cmd, "voice.stt_key") == 0) {
        res = val ? map_err(hk_voice_config_set_stt_key(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.stt_model") == 0) {
        res = val ? map_err(hk_voice_config_set_stt_model(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.stt_url") == 0) {
        res = val ? map_err(hk_voice_config_set_stt_url(val)) : "error: bad value";
    } else if (strcmp(cmd, "voice.tts") == 0) {
        if (!val) {
            res = "error: bad value";
        } else if (strcmp(val, "gemini") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_GEMINI));
        } else if (strcmp(val, "azure") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_AZURE));
        } else if (strcmp(val, "relay") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_RELAY));
        } else if (strcmp(val, "minimax") == 0) {
            res = map_err(hk_voice_config_set_tts_mode(HK_TTS_MINIMAX));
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
    } else if (strcmp(cmd, "voice.tts_speed") == 0) {
        int spd = 0;
        if (!parse_int_strict(val, HK_TTS_SPEED_MIN, HK_TTS_SPEED_MAX, false, &spd)) {
            res = "error: bad value";
        } else {
            res = map_err(hk_voice_config_set_tts_speed((uint8_t)spd));
        }
    } else if (strcmp(cmd, "voice.tts_pitch") == 0) {
        int pit = 0;
        if (!parse_int_strict(val, HK_TTS_PITCH_MIN, HK_TTS_PITCH_MAX, true, &pit)) {
            res = "error: bad value";
        } else {
            res = map_err(hk_voice_config_set_tts_pitch((int8_t)pit));
        }
    } else if (strcmp(cmd, "voice.tts_tone") == 0) {
        res = val ? map_err(hk_voice_config_set_tts_tone(val)) : "error: bad value";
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
