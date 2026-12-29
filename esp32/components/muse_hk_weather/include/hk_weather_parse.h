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

#include "hk_weather_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Parse HKO rhrread (tc) JSON and commit reading fields into *snap on success.
 * Does not modify *snap if parsing fails. */
bool hk_weather_parse_rhrread(const char *json, size_t len, hk_weather_snapshot_t *snap);

/* Parse HKO warnsum (tc) JSON, skipping actionCode=="CANCEL", sorting active
 * warnings descending by priority, and capping at HK_WEATHER_MAX_WARNINGS. */
bool hk_weather_parse_warnsum(const char *json, size_t len, hk_weather_snapshot_t *snap);

/* Parse HKO fnd (tc) JSON, keeping up to HK_WEATHER_FORECAST_DAYS entries with
 * forecastDate > today_yyyymmdd. */
bool hk_weather_parse_fnd(const char *json,
                          size_t len,
                          uint32_t today_yyyymmdd,
                          hk_weather_snapshot_t *snap);

/* Parse HKO SRS JSON into today's or tomorrow's fields of *srs. */
bool hk_weather_parse_srs(const char *json,
                          size_t len,
                          bool is_tomorrow,
                          hk_weather_srs_t *srs);

/* Compute sunset countdown / golden-hour / after-sunset state for now HKT time. */
void hk_weather_compute_sunset(const hk_weather_srs_t *srs,
                               uint32_t now_yyyymmdd,
                               int16_t now_min_of_day,
                               hk_weather_sunset_state_t *out);

/* Resolve district temperature, falling back to snap->hko_temp_c when needed. */
bool hk_weather_get_district_temp(const hk_weather_snapshot_t *snap,
                                  uint8_t district_idx,
                                  int16_t *temp_out);

/* Format a UTF-8-safe Cantonese weather briefing (<= min(cap - 1, 320) bytes).
 * Returns byte length written excluding the trailing NUL byte. */
size_t hk_weather_format_speech(const hk_weather_snapshot_t *snap,
                                uint8_t district_idx,
                                uint32_t now_yyyymmdd,
                                int16_t now_min_of_day,
                                char *out,
                                size_t cap);

/* Match a Cantonese or English utterance against weather/sunset intents and
 * the 18-district name/alias table. */
void hk_weather_match_voice_query(const char *heard_utf8,
                                  hk_weather_voice_query_t *out);

#ifdef __cplusplus
}
#endif
