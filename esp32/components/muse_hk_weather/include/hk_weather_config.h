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

#include <stdint.h>

#include "esp_err.h"
#include "hk_weather_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Load saved district index from NVS namespace "hk_weather", defaulting to
 * HK_WEATHER_DEFAULT_DISTRICT when missing or out of range. */
esp_err_t hk_weather_config_init(void);

/* Return the active district index (0..HK_WEATHER_DISTRICT_COUNT-1). */
uint8_t hk_weather_config_get_district(void);

/* Validate and persist a new district index to NVS namespace "hk_weather". */
esp_err_t hk_weather_config_set_district(uint8_t district_idx);

/* Reset the saved district back to HK_WEATHER_DEFAULT_DISTRICT and commit. */
esp_err_t hk_weather_config_reset_defaults(void);

/* Register an optional observer invoked outside the config lock after commit. */
void hk_weather_config_set_change_cb(void (*cb)(void));

#ifdef HK_HOST_TEST
void hk_weather_config_host_reset(void);
#endif

#ifdef __cplusplus
}
#endif
