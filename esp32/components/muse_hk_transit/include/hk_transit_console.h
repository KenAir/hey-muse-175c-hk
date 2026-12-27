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
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Wired-USB command hook compatible with muse_ble_wired_cmd_fn.
 * Handles transit.status, transit.profile, transit.slot, transit.reset,
 * transit.refresh, transit.speak, and transit.goto. */
bool hk_transit_console_command(const char *cmd, const char *val, const char **res_out);

/* Formats "@transit {...}\n" into caller buffer (host-testable). */
bool hk_transit_console_format_status(char *out, size_t cap);

/* Action callbacks wired by hk_transit_init() (or mocked in host tests). */
typedef struct {
    void (*on_refresh)(void);
    bool (*on_speak)(int slot_idx); /* -1 = active profile, 0..7 = specific slot */
    void (*on_goto_screen)(void);
} hk_transit_console_ops_t;

void hk_transit_console_set_ops(const hk_transit_console_ops_t *ops);
void hk_transit_console_set_write_cb(bool (*cb)(const char *s));

#ifdef __cplusplus
}
#endif
