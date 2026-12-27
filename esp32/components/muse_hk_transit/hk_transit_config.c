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

#include "hk_transit_config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "hk_transit_cfg";
static const char *NVS_NS = "hk_transit";
static const char *KEY_INIT = "inited";
static const char *KEY_PROF = "profile";
static const char *SLOT_KEYS[HK_TRANSIT_TOTAL_SLOTS] = {
    "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7"
};

static SemaphoreHandle_t s_lock;
static hk_transit_cfg_t s_cfg;
static bool s_inited;
static void (*s_change_cb)(void);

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

static bool lock_cfg(void)
{
    if (!s_lock) {
        return false;
    }
    return xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE;
}

static void unlock_cfg(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void notify_changed(void)
{
    void (*cb)(void) = s_change_cb;
    if (cb) {
        cb();
    }
}

const char *hk_transit_op_to_str(hk_transit_op_t op)
{
    switch (op) {
    case HK_OP_KMB:   return "kmb";
    case HK_OP_CTB:   return "ctb";
    case HK_OP_MTR:   return "mtr";
    case HK_OP_EMPTY:
    default:          return "empty";
    }
}

bool hk_transit_op_from_str(const char *s, hk_transit_op_t *out)
{
    if (!s || !out) {
        return false;
    }
    if (strcmp(s, "empty") == 0 || strcmp(s, "none") == 0 || s[0] == '\0') {
        *out = HK_OP_EMPTY;
        return true;
    }
    if (strcmp(s, "kmb") == 0 || strcmp(s, "KMB") == 0 || strcmp(s, "K") == 0) {
        *out = HK_OP_KMB;
        return true;
    }
    if (strcmp(s, "ctb") == 0 || strcmp(s, "CTB") == 0 || strcmp(s, "C") == 0) {
        *out = HK_OP_CTB;
        return true;
    }
    if (strcmp(s, "mtr") == 0 || strcmp(s, "MTR") == 0 || strcmp(s, "M") == 0) {
        *out = HK_OP_MTR;
        return true;
    }
    return false;
}

static bool is_safe_ascii_token(const char *s, size_t max_len, bool allow_empty)
{
    if (!s) {
        return allow_empty;
    }
    size_t n = strlen(s);
    if (n == 0) {
        return allow_empty;
    }
    if (n >= max_len) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

static bool is_safe_utf8_label(const char *s, size_t max_len)
{
    if (!s) {
        return true;
    }
    size_t n = strlen(s);
    if (n >= max_len) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F || c == '|') {
            return false;
        }
    }
    return true;
}

bool hk_transit_slot_validate(const hk_transit_slot_t *slot)
{
    if (!slot) {
        return false;
    }
    if (slot->op == HK_OP_EMPTY) {
        return true;
    }
    if (slot->op != HK_OP_KMB && slot->op != HK_OP_CTB && slot->op != HK_OP_MTR) {
        return false;
    }
    if (!is_safe_ascii_token(slot->route, HK_TRANSIT_ROUTE_MAX, false)) {
        return false;
    }
    if (!is_safe_ascii_token(slot->stop_id, HK_TRANSIT_STOP_ID_MAX, false)) {
        return false;
    }
    if (!is_safe_ascii_token(slot->service_type, HK_TRANSIT_SVC_MAX, true)) {
        return false;
    }
    if (!is_safe_ascii_token(slot->dest_code, HK_TRANSIT_DEST_CODE_MAX, true)) {
        return false;
    }
    if (!is_safe_utf8_label(slot->stop_name, HK_TRANSIT_NAME_MAX) ||
        !is_safe_utf8_label(slot->dest_name, HK_TRANSIT_NAME_MAX)) {
        return false;
    }
    if (slot->op == HK_OP_MTR) {
        if (strcmp(slot->dir, "UP") != 0 && strcmp(slot->dir, "DOWN") != 0) {
            return false;
        }
    } else {
        if (strcmp(slot->dir, "O") != 0 && strcmp(slot->dir, "I") != 0) {
            return false;
        }
    }
    return true;
}

bool hk_transit_slot_serialize(const hk_transit_slot_t *slot, char *out, size_t cap)
{
    if (!slot || !out || cap == 0 || !hk_transit_slot_validate(slot)) {
        return false;
    }
    if (slot->op == HK_OP_EMPTY) {
        int n = snprintf(out, cap, "empty|||||||");
        return n > 0 && (size_t)n < cap;
    }
    const char *svc = slot->service_type[0] ? slot->service_type : (slot->op == HK_OP_KMB ? "1" : "");
    int n = snprintf(out, cap, "%s|%s|%s|%s|%s|%s|%s|%s",
                     hk_transit_op_to_str(slot->op),
                     slot->route,
                     slot->dir,
                     svc,
                     slot->stop_id,
                     slot->dest_code,
                     slot->stop_name,
                     slot->dest_name);
    return n > 0 && (size_t)n < cap;
}

bool hk_transit_slot_parse(const char *str, hk_transit_slot_t *out)
{
    if (!str || !out) {
        return false;
    }
    if (strcmp(str, "empty") == 0 || strcmp(str, "none") == 0) {
        memset(out, 0, sizeof(*out));
        out->op = HK_OP_EMPTY;
        return true;
    }
    hk_transit_slot_t tmp;
    memset(&tmp, 0, sizeof(tmp));

    const char *fields[8];
    size_t lens[8];
    const char *p = str;
    for (int i = 0; i < 8; i++) {
        fields[i] = p;
        if (i < 7) {
            const char *bar = strchr(p, '|');
            if (!bar) {
                return false;
            }
            lens[i] = (size_t)(bar - p);
            p = bar + 1;
        } else {
            if (strchr(p, '|') != NULL) {
                return false;
            }
            lens[i] = strlen(p);
        }
    }

    char op_buf[12];
    if (lens[0] >= sizeof(op_buf)) {
        return false;
    }
    memcpy(op_buf, fields[0], lens[0]);
    op_buf[lens[0]] = '\0';
    if (!hk_transit_op_from_str(op_buf, &tmp.op)) {
        return false;
    }
    if (tmp.op == HK_OP_EMPTY) {
        memset(out, 0, sizeof(*out));
        out->op = HK_OP_EMPTY;
        return true;
    }

    if (lens[1] >= sizeof(tmp.route) ||
        lens[2] >= sizeof(tmp.dir) ||
        lens[3] >= sizeof(tmp.service_type) ||
        lens[4] >= sizeof(tmp.stop_id) ||
        lens[5] >= sizeof(tmp.dest_code) ||
        lens[6] >= sizeof(tmp.stop_name) ||
        lens[7] >= sizeof(tmp.dest_name)) {
        return false;
    }
    memcpy(tmp.route, fields[1], lens[1]);
    memcpy(tmp.dir, fields[2], lens[2]);
    memcpy(tmp.service_type, fields[3], lens[3]);
    memcpy(tmp.stop_id, fields[4], lens[4]);
    memcpy(tmp.dest_code, fields[5], lens[5]);
    memcpy(tmp.stop_name, fields[6], lens[6]);
    memcpy(tmp.dest_name, fields[7], lens[7]);

    if (tmp.op == HK_OP_KMB && tmp.service_type[0] == '\0') {
        copy_str(tmp.service_type, sizeof(tmp.service_type), "1");
    }
    if (!hk_transit_slot_validate(&tmp)) {
        return false;
    }
    *out = tmp;
    return true;
}

static void set_demo_slot(hk_transit_slot_t *s,
                          hk_transit_op_t op,
                          const char *route,
                          const char *dir,
                          const char *svc,
                          const char *stop_id,
                          const char *dest_code,
                          const char *stop_name,
                          const char *dest_name)
{
    memset(s, 0, sizeof(*s));
    s->op = op;
    copy_str(s->route, sizeof(s->route), route);
    copy_str(s->dir, sizeof(s->dir), dir);
    copy_str(s->service_type, sizeof(s->service_type), svc);
    copy_str(s->stop_id, sizeof(s->stop_id), stop_id);
    copy_str(s->dest_code, sizeof(s->dest_code), dest_code);
    copy_str(s->stop_name, sizeof(s->stop_name), stop_name);
    copy_str(s->dest_name, sizeof(s->dest_name), dest_name);
}

void hk_transit_fill_defaults(hk_transit_cfg_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->active_profile = 0;

    /* Live-verified Hong Kong out-of-box demo bookmarks:
     * Profile 0 (返工組): Mong Kok hub (KMB 1A, MTR KTL/TWL, CTB A21).
     * Profile 1 (放工組): TST / Kwun Tong / Central / Mong Kok return. */
    set_demo_slot(&out->slots[0], HK_OP_KMB, "1A",  "O",    "1", "6AB438AD3AE100DD", "", "旺角奶路臣街", "尖沙咀碼頭");
    set_demo_slot(&out->slots[1], HK_OP_MTR, "KTL", "UP",   "",  "MOK",              "", "旺角",         "調景嶺");
    set_demo_slot(&out->slots[2], HK_OP_MTR, "TWL", "DOWN", "",  "MOK",              "", "旺角",         "中環");
    set_demo_slot(&out->slots[3], HK_OP_CTB, "A21", "O",    "",  "001553",           "", "雅蘭中心",     "機場");

    set_demo_slot(&out->slots[4], HK_OP_KMB, "1A",  "I",    "1", "8D804CFD9C7B9042", "", "尖沙咀碼頭",   "中秀茂坪");
    set_demo_slot(&out->slots[5], HK_OP_MTR, "KTL", "DOWN", "",  "KWT",              "", "觀塘",         "黃埔");
    set_demo_slot(&out->slots[6], HK_OP_MTR, "ISL", "UP",   "",  "CEN",              "", "中環",         "柴灣");
    set_demo_slot(&out->slots[7], HK_OP_CTB, "A21", "I",    "",  "001775",           "", "旺角中心",     "紅磡站");
}

static esp_err_t persist_all_locked(const hk_transit_cfg_t *cfg)
{
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    char buf[HK_TRANSIT_SERIAL_MAX];
    err = nvs_set_u8(h, KEY_INIT, 1);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, KEY_PROF, cfg->active_profile);
    }
    for (int i = 0; err == ESP_OK && i < HK_TRANSIT_TOTAL_SLOTS; i++) {
        if (!hk_transit_slot_serialize(&cfg->slots[i], buf, sizeof(buf))) {
            err = ESP_ERR_INVALID_ARG;
            break;
        }
        err = nvs_set_str(h, SLOT_KEYS[i], buf);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t hk_transit_config_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    hk_transit_cfg_t loaded;
    hk_transit_fill_defaults(&loaded);

    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        uint8_t inited = 0;
        if (nvs_get_u8(h, KEY_INIT, &inited) == ESP_OK && inited == 1) {
            uint8_t prof = 0;
            if (nvs_get_u8(h, KEY_PROF, &prof) == ESP_OK && prof < HK_TRANSIT_PROFILES) {
                loaded.active_profile = prof;
            }
            for (int i = 0; i < HK_TRANSIT_TOTAL_SLOTS; i++) {
                char buf[HK_TRANSIT_SERIAL_MAX];
                size_t len = sizeof(buf);
                if (nvs_get_str(h, SLOT_KEYS[i], buf, &len) == ESP_OK) {
                    hk_transit_slot_t parsed;
                    if (hk_transit_slot_parse(buf, &parsed)) {
                        loaded.slots[i] = parsed;
                    }
                }
            }
        }
        nvs_close(h);
        err = ESP_OK;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }

    if (lock_cfg()) {
        s_cfg = loaded;
        s_inited = true;
        unlock_cfg();
    }
    ESP_LOGI(TAG, "transit config ready (profile=%u)", (unsigned)loaded.active_profile);
    return err;
}

void hk_transit_config_get(hk_transit_cfg_t *out)
{
    if (!out) {
        return;
    }
    if (!s_inited) {
        hk_transit_fill_defaults(out);
        return;
    }
    if (lock_cfg()) {
        *out = s_cfg;
        unlock_cfg();
    } else {
        hk_transit_fill_defaults(out);
    }
}

uint8_t hk_transit_config_get_profile(void)
{
    uint8_t p = 0;
    if (s_inited && lock_cfg()) {
        p = s_cfg.active_profile;
        unlock_cfg();
    }
    return p;
}

esp_err_t hk_transit_config_set_profile(uint8_t profile)
{
    if (profile >= HK_TRANSIT_PROFILES) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        esp_err_t init_err = hk_transit_config_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }

    esp_err_t err = ESP_OK;
    if (!lock_cfg()) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h = 0;
    err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        uint8_t inited = 0;
        if (nvs_get_u8(h, KEY_INIT, &inited) != ESP_OK || inited != 1) {
            nvs_close(h);
            hk_transit_cfg_t next = s_cfg;
            next.active_profile = profile;
            err = persist_all_locked(&next);
            if (err == ESP_OK) {
                s_cfg.active_profile = profile;
            }
        } else {
            err = nvs_set_u8(h, KEY_PROF, profile);
            if (err == ESP_OK) {
                err = nvs_commit(h);
            }
            nvs_close(h);
            if (err == ESP_OK) {
                s_cfg.active_profile = profile;
            }
        }
    }
    unlock_cfg();
    if (err == ESP_OK) {
        notify_changed();
    }
    return err;
}

bool hk_transit_config_get_slot(uint8_t slot_idx, hk_transit_slot_t *out)
{
    if (!out || slot_idx >= HK_TRANSIT_TOTAL_SLOTS) {
        return false;
    }
    hk_transit_cfg_t cfg;
    hk_transit_config_get(&cfg);
    *out = cfg.slots[slot_idx];
    return true;
}

esp_err_t hk_transit_config_set_slot(uint8_t slot_idx, const hk_transit_slot_t *slot)
{
    if (slot_idx >= HK_TRANSIT_TOTAL_SLOTS || !slot || !hk_transit_slot_validate(slot)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        esp_err_t init_err = hk_transit_config_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }

    hk_transit_slot_t norm;
    memset(&norm, 0, sizeof(norm));
    if (slot->op != HK_OP_EMPTY) {
        norm = *slot;
        if (norm.op == HK_OP_KMB && norm.service_type[0] == '\0') {
            copy_str(norm.service_type, sizeof(norm.service_type), "1");
        }
    }

    char buf[HK_TRANSIT_SERIAL_MAX];
    if (!hk_transit_slot_serialize(&norm, buf, sizeof(buf))) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!lock_cfg()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    nvs_handle_t h = 0;
    err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        uint8_t inited = 0;
        if (nvs_get_u8(h, KEY_INIT, &inited) != ESP_OK || inited != 1) {
            nvs_close(h);
            hk_transit_cfg_t next = s_cfg;
            next.slots[slot_idx] = norm;
            err = persist_all_locked(&next);
            if (err == ESP_OK) {
                s_cfg.slots[slot_idx] = norm;
            }
        } else {
            err = nvs_set_str(h, SLOT_KEYS[slot_idx], buf);
            if (err == ESP_OK) {
                err = nvs_commit(h);
            }
            nvs_close(h);
            if (err == ESP_OK) {
                s_cfg.slots[slot_idx] = norm;
            }
        }
    }
    unlock_cfg();
    if (err == ESP_OK) {
        notify_changed();
    }
    return err;
}

esp_err_t hk_transit_config_reset_defaults(void)
{
    if (!s_inited) {
        esp_err_t init_err = hk_transit_config_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }
    hk_transit_cfg_t def;
    hk_transit_fill_defaults(&def);
    if (!lock_cfg()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = persist_all_locked(&def);
    if (err == ESP_OK) {
        s_cfg = def;
    }
    unlock_cfg();
    if (err == ESP_OK) {
        notify_changed();
    }
    return err;
}

void hk_transit_config_set_change_cb(void (*cb)(void))
{
    s_change_cb = cb;
}

#ifdef HK_HOST_TEST
void hk_transit_config_host_reset(void)
{
    if (s_lock) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
    }
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_inited = false;
    s_change_cb = NULL;
}
#endif
