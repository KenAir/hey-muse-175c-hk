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

#include "hk_weather_db.h"

#include <stddef.h>
#include <string.h>

#define ARR_LEN(a) (sizeof(a) / sizeof((a)[0]))

static const hk_weather_district_info_t s_districts[HK_WEATHER_DISTRICT_COUNT] = {
    /* Hong Kong Island (0..3) */
    {
        .idx = 0,
        .region = HK_REGION_HKI,
        .name_zh = "中西區",
        .name_en = "Central & Western",
        .temp_station = "香港公園",
        .fallback_station = "香港天文台",
        .aliases_csv = "中環,上環,西環,金鐘,山頂,Central",
    },
    {
        .idx = 1,
        .region = HK_REGION_HKI,
        .name_zh = "灣仔",
        .name_en = "Wan Chai",
        .temp_station = "跑馬地",
        .fallback_station = "香港公園",
        .aliases_csv = "銅鑼灣,天后,大坑,跑馬地,Causeway Bay,Wan Chai",
    },
    {
        .idx = 2,
        .region = HK_REGION_HKI,
        .name_zh = "東區",
        .name_en = "Eastern",
        .temp_station = "筲箕灣",
        .fallback_station = "跑馬地",
        .aliases_csv = "北角,鰂魚涌,太古,西灣河,柴灣,小西灣,杏花邨",
    },
    {
        .idx = 3,
        .region = HK_REGION_HKI,
        .name_zh = "南區",
        .name_en = "Southern",
        .temp_station = "黃竹坑",
        .fallback_station = "赤柱",
        .aliases_csv = "香港仔,鴨脷洲,淺水灣,赤柱,數碼港",
    },

    /* Kowloon (4..8) */
    {
        .idx = 4,
        .region = HK_REGION_KLN,
        .name_zh = "油尖旺",
        .name_en = "Yau Tsim Mong",
        .temp_station = "香港天文台",
        .fallback_station = "京士柏",
        .aliases_csv = "尖沙咀,旺角,油麻地,佐敦,太子,大角咀,西九,TST,Mong Kok",
    },
    {
        .idx = 5,
        .region = HK_REGION_KLN,
        .name_zh = "深水埗",
        .name_en = "Sham Shui Po",
        .temp_station = "深水埗",
        .fallback_station = "京士柏",
        .aliases_csv = "長沙灣,荔枝角,美孚,石硤尾",
    },
    {
        .idx = 6,
        .region = HK_REGION_KLN,
        .name_zh = "九龍城",
        .name_en = "Kowloon City",
        .temp_station = "九龍城",
        .fallback_station = "啟德跑道公園",
        .aliases_csv = "紅磡,土瓜灣,何文田,九龍塘,啟德",
    },
    {
        .idx = 7,
        .region = HK_REGION_KLN,
        .name_zh = "黃大仙",
        .name_en = "Wong Tai Sin",
        .temp_station = "黃大仙",
        .fallback_station = "九龍城",
        .aliases_csv = "鑽石山,慈雲山,新蒲崗,樂富,彩虹",
    },
    {
        .idx = 8,
        .region = HK_REGION_KLN,
        .name_zh = "觀塘",
        .name_en = "Kwun Tong",
        .temp_station = "觀塘",
        .fallback_station = "啟德跑道公園",
        .aliases_csv = "九龍灣,牛頭角,藍田,油塘,秀茂坪,Kwun Tong",
    },

    /* New Territories (9..17) */
    {
        .idx = 9,
        .region = HK_REGION_NT,
        .name_zh = "葵青",
        .name_en = "Kwai Tsing",
        .temp_station = "青衣",
        .fallback_station = "荃灣城門谷",
        .aliases_csv = "葵涌,葵芳,葵興,青衣",
    },
    {
        .idx = 10,
        .region = HK_REGION_NT,
        .name_zh = "荃灣",
        .name_en = "Tsuen Wan",
        .temp_station = "荃灣城門谷",
        .fallback_station = "荃灣可觀",
        .aliases_csv = "荃灣,深井,馬灣",
    },
    {
        .idx = 11,
        .region = HK_REGION_NT,
        .name_zh = "屯門",
        .name_en = "Tuen Mun",
        .temp_station = "屯門",
        .fallback_station = "元朗公園",
        .aliases_csv = "屯門,黃金海岸,Tuen Mun",
    },
    {
        .idx = 12,
        .region = HK_REGION_NT,
        .name_zh = "元朗",
        .name_en = "Yuen Long",
        .temp_station = "元朗公園",
        .fallback_station = "流浮山",
        .aliases_csv = "元朗,天水圍,錦上路,洪水橋",
    },
    {
        .idx = 13,
        .region = HK_REGION_NT,
        .name_zh = "北區",
        .name_en = "North",
        .temp_station = "打鼓嶺",
        .fallback_station = "大埔",
        .aliases_csv = "上水,粉嶺,沙頭角",
    },
    {
        .idx = 14,
        .region = HK_REGION_NT,
        .name_zh = "大埔",
        .name_en = "Tai Po",
        .temp_station = "大埔",
        .fallback_station = "大美督",
        .aliases_csv = "大埔,太和,科學園,Tai Po",
    },
    {
        .idx = 15,
        .region = HK_REGION_NT,
        .name_zh = "沙田",
        .name_en = "Sha Tin",
        .temp_station = "沙田",
        .fallback_station = "大埔",
        .aliases_csv = "沙田,大圍,火炭,馬鞍山,Sha Tin",
    },
    {
        .idx = 16,
        .region = HK_REGION_NT,
        .name_zh = "西貢",
        .name_en = "Sai Kung",
        .temp_station = "將軍澳",
        .fallback_station = "西貢",
        .aliases_csv = "將軍澳,坑口,寶琳,康城,調景嶺,西貢,TKO",
    },
    {
        .idx = 17,
        .region = HK_REGION_NT,
        .name_zh = "離島區",
        .name_en = "Islands",
        .temp_station = "長洲",
        .fallback_station = "赤鱲角",
        .aliases_csv = "東涌,機場,大嶼山,長洲,南丫島,坪洲,梅窩,愉景灣,離島",
    },
};

typedef struct {
    const char *code;
    const char *label_zh;
    const char *label_en;
    uint8_t priority;
    uint8_t severity;
} hk_warning_meta_t;

static const hk_warning_meta_t s_warning_table[] = {
    /* Tropical cyclone signals (80..100) */
    { "TC10",   "10號風球", "T10",          100, 2 },
    { "TC9",    "9號風球",  "T9",            98, 2 },
    { "TC8NE",  "8號風球",  "T8",            90, 2 },
    { "TC8NW",  "8號風球",  "T8",            90, 2 },
    { "TC8SE",  "8號風球",  "T8",            90, 2 },
    { "TC8SW",  "8號風球",  "T8",            90, 2 },
    { "TC3",    "3號風球",  "T3",            82, 1 },
    { "TC1",    "1號風球",  "T1",            80, 1 },

    /* Rainstorm warnings (75..95) */
    { "WRAINB", "黑雨",     "Black Rain",    95, 2 },
    { "WRAINR", "紅雨",     "Red Rain",      85, 2 },
    { "WRAINA", "黃雨",     "Amber Rain",    75, 1 },

    /* Thunderstorm (70) */
    { "WTS",    "雷暴",     "Thunderstorm",  70, 1 },

    /* Temperature warnings (60) */
    { "WHOT",   "酷熱",     "Very Hot",      60, 1 },
    { "WCOLD",  "寒冷",     "Cold",          60, 1 },

    /* Life-safety & other HKO warnings (50..96) */
    { "WFIRER", "紅色火災", "Red Fire",      50, 2 },
    { "WFIREY", "黃色火災", "Yellow Fire",   50, 0 },
    { "WMSGNL", "季候風",   "Monsoon",       50, 1 },
    { "WFROST", "霜凍",     "Frost",         50, 0 },
    { "WFNTSA", "新界水浸", "NT Flooding",   65, 1 },
    { "WL",     "山泥傾瀉", "Landslip",      68, 1 },
    { "WTMW",   "海嘯",     "Tsunami",       96, 2 },
};

static const hk_warning_meta_t *find_warning_meta(const char *key)
{
    if (!key || key[0] == '\0') {
        return NULL;
    }
    for (size_t i = 0; i < ARR_LEN(s_warning_table); ++i) {
        if (strcmp(s_warning_table[i].code, key) == 0) {
            return &s_warning_table[i];
        }
    }
    return NULL;
}

const hk_weather_district_info_t *hk_weather_db_district(uint8_t idx)
{
    if (idx >= HK_WEATHER_DISTRICT_COUNT) {
        return NULL;
    }
    return &s_districts[idx];
}

int hk_weather_db_find_district_by_rain_place(const char *place_tc)
{
    if (!place_tc || place_tc[0] == '\0') {
        return -1;
    }
    for (size_t i = 0; i < HK_WEATHER_DISTRICT_COUNT; ++i) {
        if (strcmp(s_districts[i].name_zh, place_tc) == 0) {
            return (int)i;
        }
    }
    return -1;
}

uint8_t hk_weather_db_region_districts(hk_weather_region_t region,
                                       uint8_t *out_indices,
                                       uint8_t max_out)
{
    if (!out_indices || max_out == 0 || (int)region < 0 || region >= HK_REGION_COUNT) {
        return 0;
    }
    uint8_t count = 0;
    for (size_t i = 0; i < HK_WEATHER_DISTRICT_COUNT && count < max_out; ++i) {
        if (s_districts[i].region == region) {
            out_indices[count++] = s_districts[i].idx;
        }
    }
    return count;
}

const char *hk_weather_db_region_name(hk_weather_region_t region, bool zh_hk)
{
    switch (region) {
    case HK_REGION_HKI:
        return zh_hk ? "港島" : "HK Island";
    case HK_REGION_KLN:
        return zh_hk ? "九龍" : "Kowloon";
    case HK_REGION_NT:
        return zh_hk ? "新界" : "New Territories";
    default:
        return "";
    }
}

const char *hk_weather_db_icon_label(int icon_code, bool zh_hk)
{
    switch (icon_code) {
    /* Sunny / showers (50..54) */
    case 50:
        return zh_hk ? "晴" : "Sunny";
    case 51:
        return zh_hk ? "間有陽光" : "Sunny Periods";
    case 52:
        return zh_hk ? "短暫陽光" : "Sunny Intervals";
    case 53:
        return zh_hk ? "幾陣驟雨" : "Few Showers";
    case 54:
        return zh_hk ? "驟雨" : "Showers";

    /* Cloudy / rain / thunderstorm (60..65) */
    case 60:
        return zh_hk ? "多雲" : "Cloudy";
    case 61:
        return zh_hk ? "密雲" : "Overcast";
    case 62:
        return zh_hk ? "微雨" : "Light Rain";
    case 63:
        return zh_hk ? "有雨" : "Rain";
    case 64:
        return zh_hk ? "大雨" : "Heavy Rain";
    case 65:
        return zh_hk ? "雷暴" : "Thunderstorm";

    /* Nighttime fine / cloudy (70..77) */
    case 70:
    case 71:
    case 72:
    case 73:
    case 74:
    case 75:
        return zh_hk ? "天晴" : "Fine";
    case 76:
        return zh_hk ? "大致多雲" : "Mainly Cloudy";
    case 77:
        return zh_hk ? "大致天晴" : "Mainly Fine";

    /* Wind / moisture / visibility (80..85) */
    case 80:
        return zh_hk ? "大風" : "Windy";
    case 81:
        return zh_hk ? "乾燥" : "Dry";
    case 82:
        return zh_hk ? "潮濕" : "Humid";
    case 83:
        return zh_hk ? "霧" : "Fog";
    case 84:
        return zh_hk ? "薄霧" : "Mist";
    case 85:
        return zh_hk ? "煙霞" : "Haze";

    /* Temperature (90..93) */
    case 90:
        return zh_hk ? "酷熱" : "Hot";
    case 91:
        return zh_hk ? "炎熱" : "Warm";
    case 92:
        return zh_hk ? "清涼" : "Cool";
    case 93:
        return zh_hk ? "寒冷" : "Cold";

    default:
        return zh_hk ? "多雲" : "Cloudy";
    }
}

bool hk_weather_db_warning_info(const char *code,
                                const char *type_key,
                                const char **zh_out,
                                const char **en_out,
                                uint8_t *prio_out,
                                uint8_t *level_out)
{
    const hk_warning_meta_t *meta = find_warning_meta(code);
    if (!meta) {
        meta = find_warning_meta(type_key);
    }
    if (!meta) {
        return false;
    }
    if (zh_out) {
        *zh_out = meta->label_zh;
    }
    if (en_out) {
        *en_out = meta->label_en;
    }
    if (prio_out) {
        *prio_out = meta->priority;
    }
    if (level_out) {
        *level_out = meta->severity;
    }
    return true;
}
