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

#include <stdbool.h>
#include <stdint.h>

#include "hk_weather_types.h"

#ifdef __cplusplus
extern "C" {
#endif

const hk_weather_district_info_t *hk_weather_db_district(uint8_t idx);
int hk_weather_db_find_district_by_rain_place(const char *place_tc);
uint8_t hk_weather_db_region_districts(hk_weather_region_t region,
                                       uint8_t *out_indices,
                                       uint8_t max_out);
const char *hk_weather_db_region_name(hk_weather_region_t region, bool zh_hk);
const char *hk_weather_db_icon_label(int icon_code, bool zh_hk);
bool hk_weather_db_warning_info(const char *code,
                                const char *type_key,
                                const char **zh_out,
                                const char **en_out,
                                uint8_t *prio_out,
                                uint8_t *level_out);

#ifdef __cplusplus
}
#endif
