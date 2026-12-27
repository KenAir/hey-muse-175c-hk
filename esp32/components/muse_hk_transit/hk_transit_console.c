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

#include "hk_transit_console.h"
#include "hk_transit_config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#ifndef HK_HOST_TEST
#include "esp_heap_caps.h"
#endif

static hk_transit_console_ops_t s_ops;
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
 * single-call TX ring helper, so long @transit JSON lines always succeed. */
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

void hk_transit_console_set_ops(const hk_transit_console_ops_t *ops)
{
    if (ops) {
        s_ops = *ops;
    } else {
        memset(&s_ops, 0, sizeof(s_ops));
    }
}

void hk_transit_console_set_write_cb(bool (*cb)(const char *s))
{
    s_write_cb = cb;
}

static char *status_json_alloc(const hk_transit_cfg_t *cfg)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    bool ok = (cJSON_AddNumberToObject(root, "profile", cfg->active_profile) != NULL);
    cJSON *arr = ok ? cJSON_AddArrayToObject(root, "slots") : NULL;
    ok = ok && (arr != NULL);
    for (int i = 0; ok && i < HK_TRANSIT_TOTAL_SLOTS; i++) {
        const hk_transit_slot_t *s = &cfg->slots[i];
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            ok = false;
            break;
        }
        ok = (cJSON_AddStringToObject(o, "op", hk_transit_op_to_str(s->op)) != NULL &&
              cJSON_AddStringToObject(o, "route", s->route) != NULL &&
              cJSON_AddStringToObject(o, "dir", s->dir) != NULL &&
              cJSON_AddStringToObject(o, "svc", s->service_type) != NULL &&
              cJSON_AddStringToObject(o, "stop_id", s->stop_id) != NULL &&
              cJSON_AddStringToObject(o, "dest_code", s->dest_code) != NULL &&
              cJSON_AddStringToObject(o, "stop_name", s->stop_name) != NULL &&
              cJSON_AddStringToObject(o, "dest_name", s->dest_name) != NULL);
        if (!ok || !cJSON_AddItemToArray(arr, o)) {
            cJSON_Delete(o);
            ok = false;
            break;
        }
    }
    char *printed = ok ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    return printed;
}

bool hk_transit_console_format_status(char *out, size_t cap)
{
    if (!out || cap < 16) {
        return false;
    }
    hk_transit_cfg_t cfg;
    hk_transit_config_get(&cfg);
    char *json = status_json_alloc(&cfg);
    if (!json) {
        return false;
    }
    int n = snprintf(out, cap, "@transit %s\n", json);
    cJSON_free(json);
    return n > 0 && (size_t)n < cap;
}

bool hk_transit_console_command(const char *cmd, const char *val, const char **res_out)
{
    if (!cmd || strncmp(cmd, "transit.", 8) != 0) {
        return false;
    }
    const char *res = "ok";

    if (strcmp(cmd, "transit.status") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else {
            hk_transit_cfg_t cfg;
            hk_transit_config_get(&cfg);
            char *json = status_json_alloc(&cfg);
            if (!json) {
                res = "error: out of memory";
            } else {
                size_t cap = strlen(json) + 12;
                char *line = (char *)hk_alloc(cap);
                if (!line) {
                    res = "error: out of memory";
                } else {
                    snprintf(line, cap, "@transit %s\n", json);
                    if (!write_console(line)) {
                        res = "error: console write failed";
                    }
                    hk_free(line);
                }
                cJSON_free(json);
            }
        }
    } else if (strcmp(cmd, "transit.profile") == 0) {
        if (!val || (strcmp(val, "0") != 0 && strcmp(val, "1") != 0)) {
            res = "error: bad value";
        } else {
            res = map_err(hk_transit_config_set_profile((uint8_t)(val[0] - '0')));
        }
    } else if (strcmp(cmd, "transit.slot") == 0) {
        /* Format: "<idx>|<op>|<route>|<dir>|<svc>|<stop_id>|<dest_code>|<stop_name>|<dest_name>" */
        if (!val || val[0] < '0' || val[0] > '7' || val[1] != '|') {
            res = "error: bad value";
        } else {
            uint8_t idx = (uint8_t)(val[0] - '0');
            hk_transit_slot_t parsed;
            if (!hk_transit_slot_parse(val + 2, &parsed)) {
                res = "error: bad value";
            } else {
                res = map_err(hk_transit_config_set_slot(idx, &parsed));
            }
        }
    } else if (strcmp(cmd, "transit.reset") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else {
            res = map_err(hk_transit_config_reset_defaults());
        }
    } else if (strcmp(cmd, "transit.refresh") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else if (s_ops.on_refresh) {
            s_ops.on_refresh();
        }
    } else if (strcmp(cmd, "transit.speak") == 0) {
        int slot_idx = -1;
        bool ok_arg = true;
        if (val && val[0] != '\0') {
            if (val[0] >= '0' && val[0] <= '7' && val[1] == '\0') {
                slot_idx = val[0] - '0';
            } else {
                ok_arg = false;
            }
        }
        if (!ok_arg) {
            res = "error: bad value";
        } else if (!s_ops.on_speak || !s_ops.on_speak(slot_idx)) {
            res = "error: busy or not ready";
        }
    } else if (strcmp(cmd, "transit.goto") == 0) {
        if (val && val[0] != '\0') {
            res = "error: bad value";
        } else if (s_ops.on_goto_screen) {
            s_ops.on_goto_screen();
        }
    } else {
        res = "error: unknown transit command";
    }

    if (res_out) {
        *res_out = res;
    }
    return true;
}
