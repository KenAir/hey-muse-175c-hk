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
#include <stdint.h>

#include "esp_err.h"
#include "hk_transit_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_TRANSIT_SERIAL_MAX 192

typedef struct {
    uint8_t active_profile; /* 0 = Commute (返工組), 1 = Return (放工組) */
    hk_transit_slot_t slots[HK_TRANSIT_TOTAL_SLOTS];
} hk_transit_cfg_t;

/* Load transit bookmarks from NVS namespace "hk_transit", seeding verified
 * Hong Kong out-of-box demo defaults if never configured yet. */
esp_err_t hk_transit_config_init(void);

/* Snapshot current configuration (thread-safe). */
void hk_transit_config_get(hk_transit_cfg_t *out);

uint8_t hk_transit_config_get_profile(void);
esp_err_t hk_transit_config_set_profile(uint8_t profile);

bool hk_transit_config_get_slot(uint8_t slot_idx, hk_transit_slot_t *out);
esp_err_t hk_transit_config_set_slot(uint8_t slot_idx, const hk_transit_slot_t *slot);

/* Restore verified Hong Kong out-of-box demo defaults and persist to NVS. */
esp_err_t hk_transit_config_reset_defaults(void);

/* Register an optional change observer invoked after profile/slot updates. */
void hk_transit_config_set_change_cb(void (*cb)(void));

/* Pure helpers (host-testable) for slot validation and pipe-delimited encoding. */
const char *hk_transit_op_to_str(hk_transit_op_t op);
bool hk_transit_op_from_str(const char *s, hk_transit_op_t *out);
bool hk_transit_slot_validate(const hk_transit_slot_t *slot);
bool hk_transit_slot_serialize(const hk_transit_slot_t *slot, char *out, size_t cap);
bool hk_transit_slot_parse(const char *str, hk_transit_slot_t *out);
void hk_transit_fill_defaults(hk_transit_cfg_t *out);

#ifdef HK_HOST_TEST
void hk_transit_config_host_reset(void);
#endif

#ifdef __cplusplus
}
#endif
