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

#ifdef __cplusplus
extern "C" {
#endif

#define HK_WEATHER_DISTRICT_COUNT   18
#define HK_WEATHER_DEFAULT_DISTRICT 4   /* 油尖旺 · 香港天文台 */
#define HK_WEATHER_MAX_WARNINGS     4
#define HK_WEATHER_FORECAST_DAYS    3

typedef enum {
    HK_REGION_HKI = 0,  /* 港島 (4) */
    HK_REGION_KLN = 1,  /* 九龍 (5) */
    HK_REGION_NT  = 2,  /* 新界 (9) */
    HK_REGION_COUNT = 3
} hk_weather_region_t;

typedef struct {
    uint8_t idx;
    hk_weather_region_t region;
    const char *name_zh;          /* matches HKO rhrread rainfall.place */
    const char *name_en;
    const char *temp_station;     /* primary HKO rhrread temperature.place */
    const char *fallback_station; /* secondary HKO temperature.place */
    const char *aliases_csv;      /* spoken Cantonese/English aliases */
} hk_weather_district_info_t;

typedef struct {
    bool has_temp;
    int16_t temp_c;               /* integer °C from HKO */
    bool has_rain;
    int16_t rain_mm;              /* past-1h max mm in district */
} hk_weather_dist_reading_t;

typedef struct {
    char code[16];                /* e.g. WRAINR, TC8NE, WHOT */
    char label_zh[24];            /* e.g. 紅雨, 8號風球, 酷熱 */
    char label_en[24];            /* e.g. Red Rain, T8, Very Hot */
    uint8_t priority;             /* higher = shown first */
    uint8_t severity;             /* 0=info, 1=amber, 2=red */
} hk_weather_warning_t;

typedef struct {
    bool valid;
    uint32_t yyyymmdd;
    char week_zh[12];             /* 週一 .. 週日 */
    char week_en[8];              /* Mon .. Sun */
    int16_t min_c;
    int16_t max_c;
    int16_t icon;
    uint8_t psr_level;            /* 0=低, 1=中低, 2=中, 3=中高, 4=高 */
} hk_weather_day_fc_t;

typedef struct {
    bool valid;
    uint32_t yyyymmdd;
    int16_t rise_min;             /* minutes since 00:00 HKT, -1 if unavailable */
    int16_t transit_min;
    int16_t set_min;
    bool has_next_rise;
    uint32_t next_yyyymmdd;
    int16_t next_rise_min;
} hk_weather_srs_t;

typedef enum {
    HK_SUNSET_UNAVAILABLE = 0,
    HK_SUNSET_COUNTDOWN   = 1,    /* > 60 min before sunset */
    HK_SUNSET_GOLDEN_HOUR = 2,    /* 1..60 min before sunset */
    HK_SUNSET_AFTER_SET   = 3     /* >= sunset: show tomorrow sunrise */
} hk_weather_sunset_phase_t;

typedef struct {
    hk_weather_sunset_phase_t phase;
    int16_t mins_remaining;       /* >0 when COUNTDOWN or GOLDEN_HOUR */
    int16_t rise_min;
    int16_t transit_min;
    int16_t set_min;
    int16_t next_rise_min;
} hk_weather_sunset_state_t;

typedef struct {
    bool has_rhrread;
    int64_t rhrread_fetched_ms;
    int16_t icon;
    bool has_humidity;
    int16_t humidity_pct;
    bool has_uv;
    int16_t uv_index;
    char uv_desc_zh[16];
    hk_weather_dist_reading_t districts[HK_WEATHER_DISTRICT_COUNT];
    bool has_hko_temp;
    int16_t hko_temp_c;           /* ultimate station fallback: 香港天文台 */

    bool has_warnsum;
    int64_t warnsum_fetched_ms;
    uint8_t warning_count;
    hk_weather_warning_t warnings[HK_WEATHER_MAX_WARNINGS];

    bool has_fnd;
    int64_t fnd_fetched_ms;
    uint8_t forecast_count;
    hk_weather_day_fc_t forecast[HK_WEATHER_FORECAST_DAYS];

    hk_weather_srs_t srs;

    bool refreshing;
    bool last_net_error;
} hk_weather_snapshot_t;

typedef struct {
    bool matched;
    int8_t district_idx;          /* -1 = use saved NVS default, 0..17 = override */
    bool ask_sunset_only;
} hk_weather_voice_query_t;

#ifdef __cplusplus
}
#endif
