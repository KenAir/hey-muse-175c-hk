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

#include "hk_weather_console.h"
#include "hk_weather_config.h"
#include "hk_weather_db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#ifndef HK_HOST_TEST
#include "esp_heap_caps.h"
#endif

static hk_weather_console_ops_t s_ops;
static bool (*s_write_cb)(const char *s);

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

/* Write via stdout VFS (fwrite + fflush) rather than the 256-byte USB-JTAG
 * single-call TX ring helper, so @weather JSON lines never truncate. */
static bool write_console(const char *s)
{
    if (s_write_cb) {
        return s_write_cb(s);
    }
#ifndef HK_HOST_TEST
    size_t len = strlen(s);
    if (len == 0) {
        return true;
    }
    bool ok = (fwrite(s, 1, len, stdout) == len);
    fflush(stdout);
    return ok;
#else
    (void)s;
    return true;
#endif
}

static const char *map_err(esp_err_t err)
{
    switch (err) {
    case ESP_OK:              return "ok";
    case ESP_ERR_INVALID_ARG: return "error: bad value";
    case ESP_ERR_NO_MEM:      return "error: out of memory";
    default:                  return "error: save failed";
    }
}

/* Strict non-negative base-10 integer parse for 0..HK_WEATHER_DISTRICT_COUNT-1.
 * Rejects NULL, empty strings, signs, whitespace, trailing chars, and >= 18. */
static bool parse_district_idx(const char *val, uint8_t *out)
{
    if (!val || !out || val[0] == '\0') {
        return false;
    }
    unsigned parsed = 0;
    for (const char *p = val; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        parsed = parsed * 10u + (unsigned)(*p - '0');
        if (parsed >= HK_WEATHER_DISTRICT_COUNT) {
            return false;
        }
    }
    *out = (uint8_t)parsed;
    return true;
}

static char *status_json_alloc(uint8_t district_idx,
                               const hk_weather_snapshot_t *snap,
                               int64_t now_ms)
{
    if (district_idx >= HK_WEATHER_DISTRICT_COUNT) {
        district_idx = HK_WEATHER_DEFAULT_DISTRICT;
    }
    const hk_weather_district_info_t *info = hk_weather_db_district(district_idx);
    const hk_weather_dist_reading_t *reading = &snap->districts[district_idx];

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }

    bool ok = (cJSON_AddNumberToObject(root, "district_idx", district_idx) != NULL);

    if (ok) {
        if (info && info->name_zh) {
            ok = (cJSON_AddStringToObject(root, "district", info->name_zh) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "district") != NULL);
        }
    }

    if (ok) {
        if (reading->has_temp) {
            ok = (cJSON_AddNumberToObject(root, "temp_c", reading->temp_c) != NULL);
        } else if (snap->has_hko_temp) {
            ok = (cJSON_AddNumberToObject(root, "temp_c", snap->hko_temp_c) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "temp_c") != NULL);
        }
    }

    if (ok) {
        if (snap->has_humidity) {
            ok = (cJSON_AddNumberToObject(root, "humidity", snap->humidity_pct) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "humidity") != NULL);
        }
    }

    if (ok) {
        if (reading->has_rain) {
            ok = (cJSON_AddNumberToObject(root, "rain_mm", reading->rain_mm) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "rain_mm") != NULL);
        }
    }

    if (ok) {
        if (snap->has_uv) {
            ok = (cJSON_AddNumberToObject(root, "uv", snap->uv_index) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "uv") != NULL);
        }
    }

    if (ok) {
        if (snap->srs.valid && snap->srs.set_min >= 0 && snap->srs.set_min < 24 * 60) {
            char sunset_buf[16];
            unsigned hh = (unsigned)snap->srs.set_min / 60u;
            unsigned mm = (unsigned)snap->srs.set_min % 60u;
            snprintf(sunset_buf, sizeof(sunset_buf), "%02u:%02u", hh, mm);
            ok = (cJSON_AddStringToObject(root, "sunset", sunset_buf) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "sunset") != NULL);
        }
    }

    cJSON *warns = ok ? cJSON_AddArrayToObject(root, "warnings") : NULL;
    ok = ok && (warns != NULL);
    if (ok) {
        uint8_t count = snap->warning_count;
        if (count > HK_WEATHER_MAX_WARNINGS) {
            count = HK_WEATHER_MAX_WARNINGS;
        }
        for (uint8_t i = 0; ok && i < count; i++) {
            const hk_weather_warning_t *w = &snap->warnings[i];
            const char *lbl = (w->code[0] != '\0') ? w->code : w->label_zh;
            if (!lbl || lbl[0] == '\0') {
                continue;
            }
            cJSON *item = cJSON_CreateString(lbl);
            if (!item || !cJSON_AddItemToArray(warns, item)) {
                cJSON_Delete(item);
                ok = false;
            }
        }
    }

    if (ok) {
        if (snap->has_rhrread && now_ms >= snap->rhrread_fetched_ms) {
            uint64_t diff_ms = (uint64_t)now_ms - (uint64_t)snap->rhrread_fetched_ms;
            double age_s = (double)(diff_ms / 1000u);
            ok = (cJSON_AddNumberToObject(root, "age_s", age_s) != NULL);
        } else {
            ok = (cJSON_AddNullToObject(root, "age_s") != NULL);
        }
    }

    char *printed = ok ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    return printed;
}

static const char *handle_status(void)
{
    hk_weather_snapshot_t *snap = (hk_weather_snapshot_t *)hk_alloc(sizeof(*snap));
    if (!snap) {
        return "error: out of memory";
    }
    memset(snap, 0, sizeof(*snap));

    int64_t now_ms = 0;
    if (s_ops.get_snapshot) {
        s_ops.get_snapshot(snap, &now_ms);
    }

    uint8_t district_idx = hk_weather_config_get_district();
    char *json = status_json_alloc(district_idx, snap, now_ms);
    hk_free(snap);
    if (!json) {
        return "error: out of memory";
    }

    size_t cap = strlen(json) + 12;
    char *line = (char *)hk_alloc(cap);
    const char *res = "ok";
    if (!line) {
        res = "error: out of memory";
    } else {
        snprintf(line, cap, "@weather %s\n", json);
        if (!write_console(line)) {
            res = "error: console write failed";
        }
        hk_free(line);
    }
    cJSON_free(json);
    return res;
}

void hk_weather_console_set_ops(const hk_weather_console_ops_t *ops)
{
    if (ops) {
        s_ops = *ops;
    } else {
        memset(&s_ops, 0, sizeof(s_ops));
    }
}

void hk_weather_console_set_write_cb(bool (*cb)(const char *s))
{
    s_write_cb = cb;
}

bool hk_weather_console_command(const char *cmd, const char *val, const char **res_out)
{
    if (!cmd || strncmp(cmd, "weather.", 8) != 0) {
        return false;
    }
    const char *res = "ok";

    if (strcmp(cmd, "weather.status") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else {
            res = handle_status();
        }
    } else if (strcmp(cmd, "weather.district") == 0) {
        uint8_t idx = 0;
        if (!parse_district_idx(val, &idx)) {
            res = "error: bad value";
        } else {
            res = map_err(hk_weather_config_set_district(idx));
        }
    } else if (strcmp(cmd, "weather.refresh") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else if (!s_ops.on_refresh) {
            res = "error: busy or not ready";
        } else {
            s_ops.on_refresh();
        }
    } else if (strcmp(cmd, "weather.speak") == 0) {
        int district_idx = -1;
        bool ok_arg = true;
        if (val && val[0] != '\0') {
            uint8_t parsed = 0;
            if (!parse_district_idx(val, &parsed)) {
                ok_arg = false;
            } else {
                district_idx = (int)parsed;
            }
        }
        if (!ok_arg) {
            res = "error: bad value";
        } else if (!s_ops.on_speak || !s_ops.on_speak(district_idx)) {
            res = "error: busy or not ready";
        }
    } else if (strcmp(cmd, "weather.goto") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else if (s_ops.on_goto_screen) {
            s_ops.on_goto_screen();
        }
    } else if (strcmp(cmd, "weather.reset") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else {
            res = map_err(hk_weather_config_reset_defaults());
        }
    } else {
        res = "error: unknown weather command";
    }

    if (res_out) {
        *res_out = res;
    }
    return true;
}
