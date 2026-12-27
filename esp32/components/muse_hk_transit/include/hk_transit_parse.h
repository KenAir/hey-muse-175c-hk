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

#include "hk_transit_config.h"
#include "hk_transit_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_TRANSIT_SPEECH_MAX 480

/* Parse ISO-8601 timestamp ("YYYY-MM-DDTHH:MM:SS+08:00" or "Z") into UTC epoch
 * seconds without relying on libc mktime/timezone or system wall clock. */
bool hk_transit_parse_iso8601_utc(const char *iso, int64_t *epoch_out);

/* Parse live ETA JSON payloads from official DATA.GOV.HK endpoints. */
bool hk_transit_parse_kmb_eta(const char *json, const hk_transit_slot_t *slot, hk_transit_eta_t *out);
bool hk_transit_parse_ctb_eta(const char *json, const hk_transit_slot_t *slot, hk_transit_eta_t *out);
bool hk_transit_parse_mtr_eta(const char *json, const hk_transit_slot_t *slot, hk_transit_eta_t *out);

/* Parse on-device bus lookup JSON payloads (KMB & Citybus). */
bool hk_transit_parse_kmb_route_dir(const char *json, hk_transit_dir_info_t *out);
bool hk_transit_parse_ctb_route_info(const char *json, hk_transit_dir_info_t *out_o, hk_transit_dir_info_t *out_i);
size_t hk_transit_parse_route_stops(const char *json,
                                    char (*stop_ids_out)[HK_TRANSIT_STOP_ID_MAX],
                                    size_t max_stops);
bool hk_transit_parse_stop_name(const char *json, char *name_out, size_t cap);

/* Format natural Hong Kong Cantonese arrival readout (bounded to valid UTF-8
 * <= cap - 1 bytes). If single_slot_in_prof >= 0 (0..3), speaks only that slot;
 * otherwise speaks all non-empty slots in the profile. */
size_t hk_transit_format_speech(const hk_transit_slot_t slots[HK_TRANSIT_SLOTS_PER_PROF],
                                const hk_transit_eta_t etas[HK_TRANSIT_SLOTS_PER_PROF],
                                int single_slot_in_prof,
                                char *out, size_t cap);

typedef enum {
    HK_VOICE_Q_NONE = 0,
    HK_VOICE_Q_SPEAK_ALL = 1,       /* Speak all slots in active profile */
    HK_VOICE_Q_SPEAK_SLOT = 2,      /* Speak specific global slot (0..7) */
    HK_VOICE_Q_SWITCH_PROFILE = 3,  /* Switch to target_profile (0|1) & speak */
} hk_voice_query_kind_t;

typedef struct {
    hk_voice_query_kind_t kind;
    int8_t slot_idx;        /* 0..7 when HK_VOICE_Q_SPEAK_SLOT */
    uint8_t target_profile; /* 0..1 when HK_VOICE_Q_SWITCH_PROFILE */
} hk_voice_query_t;

/* Match a spoken Cantonese/English transit query from Screen 4 dictation against
 * the user's 8 bookmarked slots and profile keywords. */
void hk_transit_match_voice_query(const char *heard_utf8,
                                  const hk_transit_cfg_t *cfg,
                                  hk_voice_query_t *out);

#ifdef __cplusplus
}
#endif
