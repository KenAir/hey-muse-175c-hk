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

#define HK_TRANSIT_PAGE_STOPS 5

typedef struct {
    bool busy;
    bool ok;
    char error[48];
    hk_transit_op_t op;
    char route[HK_TRANSIT_ROUTE_MAX];
    hk_transit_dir_info_t dirs[2]; /* [0]=O, [1]=I */
    uint8_t dir_count;
} hk_transit_lookup_dirs_res_t;

typedef struct {
    bool busy;
    bool ok;
    char error[48];
    uint16_t page;
    uint16_t total_stops;
    uint8_t count;
    hk_transit_stop_item_t items[HK_TRANSIT_PAGE_STOPS];
} hk_transit_lookup_stops_res_t;

/* Start single PSRAM-backed transit HTTPS worker task. */
esp_err_t hk_transit_net_init(void);

/* Register local Cantonese playback hook (wired to muse_chat_speak_local). */
void hk_transit_net_set_speak_cb(bool (*cb)(const char *text));

/* Snapshot live ETAs for all 8 slots + refresh state (thread-safe). */
void hk_transit_net_get_snapshot(hk_transit_eta_t out[HK_TRANSIT_TOTAL_SLOTS],
                                 bool *refreshing_out,
                                 int64_t *last_ok_ms_out);

/* Queue async refresh of active profile's 4 slots. */
void hk_transit_net_request_refresh(void);

/* Queue async speak of active profile (-1) or specific global slot (0..7).
 * Refreshes first if cached ETA is older than 25 s or not yet fetched. */
bool hk_transit_net_request_speak(int global_slot_idx);

/* Handle a spoken Cantonese query from Screen 4 dictation button. */
bool hk_transit_net_handle_voice_query(const char *heard_utf8);

/* On-device bus editor lookups (serialized on the same PSRAM worker). */
bool hk_transit_net_lookup_bus_dirs(hk_transit_op_t op, const char *route);
void hk_transit_net_get_bus_dirs(hk_transit_lookup_dirs_res_t *out);

bool hk_transit_net_lookup_bus_stops(hk_transit_op_t op,
                                     const char *route,
                                     const char *dir,
                                     const char *service_type,
                                     uint16_t page);
void hk_transit_net_get_bus_stops(hk_transit_lookup_stops_res_t *out);

#ifdef __cplusplus
}
#endif
