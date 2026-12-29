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

#include "esp_err.h"
#include "hk_weather_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize the battery-first PSRAM weather worker and snapshot cache.
 * Safe to call multiple times (idempotent once started). */
esp_err_t hk_weather_net_init(void);

/* Register callback used by JOB_SPEAK to play Cantonese weather briefings. */
void hk_weather_net_set_speak_cb(bool (*cb)(const char *text));

/* Register callback invoked outside internal locks when UI state changes. */
void hk_weather_net_set_dirty_cb(void (*cb)(void));

/* Enqueue a selective TTL refresh (force=false) or manual refresh (force=true).
 * Returns false if forced inside the 8-second cooldown or if the queue is full. */
bool hk_weather_net_request_refresh(bool force);

/* Enqueue a Cantonese weather briefing job.
 * district_idx: -1 uses the saved NVS default, 0..17 overrides for one briefing. */
bool hk_weather_net_request_speak(int district_idx);

/* Non-blocking local voice query handler: matches heard_utf8 in memory (< 1 ms)
 * and enqueues JOB_SPEAK immediately if matched. */
bool hk_weather_net_handle_voice_query(const char *heard_utf8);

/* Copy the latest cached snapshot (and optional monotonic now_ms). */
void hk_weather_net_get_snapshot(hk_weather_snapshot_t *out, int64_t *now_ms_out);

/* Return current HKT calendar date (YYYYMMDD) and minutes since 00:00 HKT.
 * Returns false if system time is not synced (year < 2025). */
bool hk_weather_net_get_hkt_now(uint32_t *yyyymmdd_out, int16_t *min_of_day_out);

#ifdef __cplusplus
}
#endif
