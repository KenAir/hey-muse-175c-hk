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

#include "hk_weather_config.h"

#include <stdbool.h>
#include <stddef.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "hk_weather_cfg";
static const char *NVS_NS = "hk_weather";
static const char *KEY_DISTRICT = "district";

static SemaphoreHandle_t s_lock;
static uint8_t s_district = HK_WEATHER_DEFAULT_DISTRICT;
static bool s_inited;
static void (*s_change_cb)(void);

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

esp_err_t hk_weather_config_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    uint8_t loaded = HK_WEATHER_DEFAULT_DISTRICT;
    nvs_handle_t h = 0;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        uint8_t saved = 0;
        esp_err_t gerr = nvs_get_u8(h, KEY_DISTRICT, &saved);
        if (gerr == ESP_OK) {
            if (saved < HK_WEATHER_DISTRICT_COUNT) {
                loaded = saved;
            } else {
                ESP_LOGW(TAG, "saved district %u out of range, using default %u",
                         (unsigned)saved, (unsigned)HK_WEATHER_DEFAULT_DISTRICT);
            }
        }
        nvs_close(h);
        err = ESP_OK;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }

    if (lock_cfg()) {
        s_district = loaded;
        s_inited = true;
        unlock_cfg();
    }
    ESP_LOGI(TAG, "weather config ready (district=%u)", (unsigned)loaded);
    return err;
}

uint8_t hk_weather_config_get_district(void)
{
    uint8_t district = HK_WEATHER_DEFAULT_DISTRICT;
    if (s_inited && lock_cfg()) {
        district = s_district;
        unlock_cfg();
    }
    return district;
}

esp_err_t hk_weather_config_set_district(uint8_t district_idx)
{
    if (district_idx >= HK_WEATHER_DISTRICT_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        esp_err_t init_err = hk_weather_config_init();
        if (init_err != ESP_OK) {
            return init_err;
        }
    }

    if (!lock_cfg()) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ESP_OK;
    nvs_handle_t h = 0;
    err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, KEY_DISTRICT, district_idx);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
        if (err == ESP_OK) {
            s_district = district_idx;
        }
    }
    void (*cb)(void) = s_change_cb;
    unlock_cfg();

    if (err == ESP_OK && cb) {
        cb();
    }
    return err;
}

esp_err_t hk_weather_config_reset_defaults(void)
{
    return hk_weather_config_set_district(HK_WEATHER_DEFAULT_DISTRICT);
}

void hk_weather_config_set_change_cb(void (*cb)(void))
{
    if (s_lock && lock_cfg()) {
        s_change_cb = cb;
        unlock_cfg();
    } else {
        s_change_cb = cb;
    }
}

#ifdef HK_HOST_TEST
void hk_weather_config_host_reset(void)
{
    if (s_lock) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
    }
    s_district = HK_WEATHER_DEFAULT_DISTRICT;
    s_inited = false;
    s_change_cb = NULL;
}
#endif
