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

#include "nvs.h"
#include "freertos/semphr.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ENTRIES 32
#define MAX_NS_LEN  16
#define MAX_KEY_LEN 16
#define MAX_STR_LEN 520

typedef enum {
    ENTRY_NONE = 0,
    ENTRY_U8,
    ENTRY_STR,
} entry_kind_t;

typedef struct {
    bool used;
    entry_kind_t kind;
    char ns[MAX_NS_LEN];
    char key[MAX_KEY_LEN];
    uint8_t u8;
    char str[MAX_STR_LEN];
} fake_nvs_entry_t;

typedef struct {
    bool locked;
} fake_mutex_t;

static fake_nvs_entry_t s_committed[MAX_ENTRIES];
static fake_nvs_entry_t s_pending[MAX_ENTRIES];
static bool s_handle_open;
static nvs_open_mode_t s_handle_mode;
static esp_err_t s_fail_open;
static esp_err_t s_fail_set;
static esp_err_t s_fail_commit;
static int s_commit_count;
static char s_open_ns[MAX_NS_LEN];

static fake_nvs_entry_t *find_entry(fake_nvs_entry_t *tbl, const char *ns, const char *key)
{
    for (int i = 0; i < MAX_ENTRIES; i++) {
        if (tbl[i].used && strcmp(tbl[i].ns, ns) == 0 && strcmp(tbl[i].key, key) == 0) {
            return &tbl[i];
        }
    }
    return NULL;
}

static fake_nvs_entry_t *alloc_entry(fake_nvs_entry_t *tbl, const char *ns, const char *key)
{
    fake_nvs_entry_t *e = find_entry(tbl, ns, key);
    if (e) {
        return e;
    }
    for (int i = 0; i < MAX_ENTRIES; i++) {
        if (!tbl[i].used) {
            memset(&tbl[i], 0, sizeof(tbl[i]));
            tbl[i].used = true;
            assert(strlen(ns) < MAX_NS_LEN && strlen(key) < MAX_KEY_LEN);
            memcpy(tbl[i].ns, ns, strlen(ns) + 1);
            memcpy(tbl[i].key, key, strlen(key) + 1);
            return &tbl[i];
        }
    }
    return NULL;
}

static bool ns_exists(const fake_nvs_entry_t *tbl, const char *ns)
{
    for (int i = 0; i < MAX_ENTRIES; i++) {
        if (tbl[i].used && strcmp(tbl[i].ns, ns) == 0) {
            return true;
        }
    }
    return false;
}

void hk_fake_nvs_reset(void)
{
    memset(s_committed, 0, sizeof(s_committed));
    memset(s_pending, 0, sizeof(s_pending));
    s_handle_open = false;
    s_fail_open = ESP_OK;
    s_fail_set = ESP_OK;
    s_fail_commit = ESP_OK;
    s_commit_count = 0;
    s_open_ns[0] = '\0';
}

void hk_fake_nvs_set_fail_open(esp_err_t err)
{
    s_fail_open = err;
}

void hk_fake_nvs_set_fail_set(esp_err_t err)
{
    s_fail_set = err;
}

void hk_fake_nvs_set_fail_commit(esp_err_t err)
{
    s_fail_commit = err;
}

void hk_fake_nvs_seed_u8(const char *ns, const char *key, uint8_t val)
{
    fake_nvs_entry_t *e = alloc_entry(s_committed, ns, key);
    assert(e != NULL);
    e->kind = ENTRY_U8;
    e->u8 = val;
}

void hk_fake_nvs_seed_str(const char *ns, const char *key, const char *val)
{
    fake_nvs_entry_t *e = alloc_entry(s_committed, ns, key);
    assert(e != NULL);
    assert(strlen(val) < MAX_STR_LEN);
    e->kind = ENTRY_STR;
    strcpy(e->str, val);
}

int hk_fake_nvs_commit_count(void)
{
    return s_commit_count;
}

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
    if (!namespace_name || !out_handle) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_fail_open != ESP_OK) {
        return s_fail_open;
    }
    if (strlen(namespace_name) >= MAX_NS_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (open_mode == NVS_READONLY && !ns_exists(s_committed, namespace_name)) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    assert(!s_handle_open);
    memcpy(s_pending, s_committed, sizeof(s_pending));
    memcpy(s_open_ns, namespace_name, strlen(namespace_name) + 1);
    s_handle_mode = open_mode;
    s_handle_open = true;
    *out_handle = 1;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    assert(handle == 1 && s_handle_open);
    s_handle_open = false;
    s_open_ns[0] = '\0';
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == 1 && s_handle_open);
    if (s_handle_mode != NVS_READWRITE) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_fail_commit != ESP_OK) {
        return s_fail_commit;
    }
    memcpy(s_committed, s_pending, sizeof(s_committed));
    s_commit_count++;
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out_value)
{
    assert(handle == 1 && s_handle_open);
    if (!key || !out_value) {
        return ESP_ERR_INVALID_ARG;
    }
    fake_nvs_entry_t *e = find_entry(s_pending, s_open_ns, key);
    if (!e || e->kind != ENTRY_U8) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *out_value = e->u8;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    assert(handle == 1 && s_handle_open);
    if (!key || s_handle_mode != NVS_READWRITE) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(key) >= MAX_KEY_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_fail_set != ESP_OK) {
        return s_fail_set;
    }
    fake_nvs_entry_t *e = alloc_entry(s_pending, s_open_ns, key);
    if (!e) {
        return ESP_FAIL;
    }
    e->kind = ENTRY_U8;
    e->u8 = value;
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out_value, size_t *length)
{
    assert(handle == 1 && s_handle_open);
    if (!key || !length) {
        return ESP_ERR_INVALID_ARG;
    }
    fake_nvs_entry_t *e = find_entry(s_pending, s_open_ns, key);
    if (!e || e->kind != ENTRY_STR) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    size_t needed = strlen(e->str) + 1;
    if (!out_value) {
        *length = needed;
        return ESP_OK;
    }
    if (*length < needed) {
        *length = needed;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out_value, e->str, needed);
    *length = needed;
    return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value)
{
    assert(handle == 1 && s_handle_open);
    if (!key || !value || s_handle_mode != NVS_READWRITE) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(key) >= MAX_KEY_LEN || strlen(value) >= MAX_STR_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_fail_set != ESP_OK) {
        return s_fail_set;
    }
    fake_nvs_entry_t *e = alloc_entry(s_pending, s_open_ns, key);
    if (!e) {
        return ESP_FAIL;
    }
    e->kind = ENTRY_STR;
    strcpy(e->str, value);
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    assert(handle == 1 && s_handle_open);
    if (!key || s_handle_mode != NVS_READWRITE) {
        return ESP_ERR_INVALID_ARG;
    }
    fake_nvs_entry_t *e = find_entry(s_pending, s_open_ns, key);
    if (!e) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    e->used = false;
    return ESP_OK;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    fake_mutex_t *m = calloc(1, sizeof(*m));
    return m;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t wait_ticks)
{
    (void)wait_ticks;
    fake_mutex_t *m = (fake_mutex_t *)semaphore;
    assert(m != NULL);
    assert(!m->locked); /* catches re-entrant deadlock */
    m->locked = true;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    fake_mutex_t *m = (fake_mutex_t *)semaphore;
    assert(m != NULL);
    assert(m->locked); /* catches double-give */
    m->locked = false;
    return pdPASS;
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    free(semaphore);
}
