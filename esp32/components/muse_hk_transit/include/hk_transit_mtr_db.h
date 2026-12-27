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

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *code;     /* e.g. "MOK" */
    const char *name_tc;  /* e.g. "旺角" */
} hk_mtr_station_t;

typedef struct {
    const char *code;     /* e.g. "KTL" */
    const char *name_tc;  /* e.g. "觀塘綫" */
    uint32_t color_hex;   /* e.g. 0x00A651 */
    const hk_mtr_station_t *stations;
    size_t station_count;
} hk_mtr_line_t;

size_t hk_mtr_line_count(void);
const hk_mtr_line_t *hk_mtr_line_at(size_t idx);
const hk_mtr_line_t *hk_mtr_find_line(const char *line_code);

/* Lookup Traditional Chinese station name across all lines (returns NULL if unknown). */
const char *hk_mtr_station_name(const char *sta_code);

/* Resolve MTR direction ("UP" or "DOWN"), optional branch destination filter
 * (e.g. "LHP", "POA", "LOW", "LMC", or ""), and display destination TC name
 * from an origin station and destination station on the same line.
 * Returns false if line/stations are invalid or orig == dest. */
bool hk_mtr_resolve_direction(const char *line_code,
                              const char *orig_code,
                              const char *dest_code,
                              char *dir_out, size_t dir_cap,
                              char *branch_dest_out, size_t branch_cap,
                              char *dest_name_out, size_t dest_name_cap);

/* Flip direction ("UP" <-> "DOWN") for a given MTR line/station and return the
 * canonical terminal TC name for the new direction. */
bool hk_mtr_flip_direction(const char *line_code,
                           const char *orig_code,
                           const char *cur_dir,
                           char *new_dir_out, size_t new_dir_cap,
                           char *new_dest_name_out, size_t new_dest_cap);

#ifdef __cplusplus
}
#endif
