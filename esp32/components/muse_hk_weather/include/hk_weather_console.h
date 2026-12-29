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

/* Action callbacks wired by hk_weather_init() (or mocked in host tests). */
typedef struct {
    void (*on_refresh)(void);
    bool (*on_speak)(int district_idx); /* -1 = saved district, 0..17 = override */
    void (*on_goto_screen)(void);
    void (*get_snapshot)(hk_weather_snapshot_t *out, int64_t *now_ms_out);
} hk_weather_console_ops_t;

void hk_weather_console_set_ops(const hk_weather_console_ops_t *ops);
void hk_weather_console_set_write_cb(bool (*cb)(const char *s));

/* Wired-USB command hook compatible with muse_ble_wired_cmd_fn.
 * Handles weather.status, weather.district, weather.refresh, weather.speak,
 * weather.goto, and weather.reset. */
bool hk_weather_console_command(const char *cmd, const char *val, const char **res_out);

#ifdef __cplusplus
}
#endif
