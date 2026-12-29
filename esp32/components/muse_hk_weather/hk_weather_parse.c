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

#include "hk_weather_parse.h"
#include "hk_weather_db.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#define HK_WEATHER_SPEECH_MAX_BYTES 320u
#define HK_WEATHER_HKO_STATION_ZH   "香港天文台"

static bool is_ascii_alnum(unsigned char c)
{
    return (c >= '0' && c <= '9') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z');
}

static bool equals_ci(const char *a, const char *b)
{
    if (!a || !b) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool contains_word_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || needle[0] == '\0') {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p != '\0'; p++) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            bool prev_alnum = (p > hay) && is_ascii_alnum((unsigned char)p[-1]);
            bool next_alnum = (p[nlen] != '\0') && is_ascii_alnum((unsigned char)p[nlen]);
            if (!prev_alnum && !next_alnum) {
                return true;
            }
        }
    }
    return false;
}

static void copy_utf8(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && (((unsigned char)src[n] & 0xC0u) == 0x80u)) {
            n--;
        }
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static bool append_utf8_trunc(char *dst, size_t cap, size_t *pos, const char *src)
{
    if (!dst || !pos || !src || cap == 0 || *pos + 1 >= cap) {
        return false;
    }
    size_t avail = cap - 1 - *pos;
    size_t slen = strlen(src);
    if (slen <= avail) {
        if (slen > 0) {
            memcpy(dst + *pos, src, slen);
            *pos += slen;
        }
        dst[*pos] = '\0';
        return true;
    }
    size_t n = avail;
    while (n > 0 && (((unsigned char)src[n] & 0xC0u) == 0x80u)) {
        n--;
    }
    if (n > 0) {
        memcpy(dst + *pos, src, n);
        *pos += n;
        dst[*pos] = '\0';
    }
    return false;
}

static bool json_get_int16_range(const cJSON *item,
                                 int16_t min_val,
                                 int16_t max_val,
                                 int16_t *out)
{
    if (!cJSON_IsNumber(item) || !out) {
        return false;
    }
    double d = item->valuedouble;
    if (!(d >= (double)min_val && d <= (double)max_val)) {
        return false;
    }
    int rounded = (d >= 0.0) ? (int)(d + 0.5) : (int)(d - 0.5);
    if (rounded < (int)min_val) {
        rounded = (int)min_val;
    }
    if (rounded > (int)max_val) {
        rounded = (int)max_val;
    }
    *out = (int16_t)rounded;
    return true;
}

static bool parse_digits(const char *p, size_t count, uint32_t *out)
{
    if (!p || !out) {
        return false;
    }
    uint32_t v = 0;
    for (size_t i = 0; i < count; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < '0' || c > '9') {
            return false;
        }
        v = v * 10u + (uint32_t)(c - '0');
    }
    *out = v;
    return true;
}

static bool validate_ymd(uint32_t y, uint32_t m, uint32_t d)
{
    return (y >= 1970u && y <= 2200u && m >= 1u && m <= 12u && d >= 1u && d <= 31u);
}

static bool parse_yyyymmdd_compact(const char *s, uint32_t *out)
{
    if (!s || !out || strlen(s) != 8u) {
        return false;
    }
    uint32_t y = 0, m = 0, d = 0;
    if (!parse_digits(s, 4u, &y) ||
        !parse_digits(s + 4, 2u, &m) ||
        !parse_digits(s + 6, 2u, &d) ||
        !validate_ymd(y, m, d)) {
        return false;
    }
    *out = y * 10000u + m * 100u + d;
    return true;
}

static bool parse_date_hyphen(const char *s, uint32_t *out)
{
    if (!s || !out || strlen(s) != 10u || s[4] != '-' || s[7] != '-') {
        return false;
    }
    uint32_t y = 0, m = 0, d = 0;
    if (!parse_digits(s, 4u, &y) ||
        !parse_digits(s + 5, 2u, &m) ||
        !parse_digits(s + 8, 2u, &d) ||
        !validate_ymd(y, m, d)) {
        return false;
    }
    *out = y * 10000u + m * 100u + d;
    return true;
}

static bool parse_hhmm(const char *s, int16_t *out)
{
    if (!s || !out || strlen(s) != 5u || s[2] != ':') {
        return false;
    }
    uint32_t hh = 0, mm = 0;
    if (!parse_digits(s, 2u, &hh) || !parse_digits(s + 3, 2u, &mm)) {
        return false;
    }
    if (hh > 23u || mm > 59u) {
        return false;
    }
    *out = (int16_t)(hh * 60u + mm);
    return true;
}

static bool find_station_temp(const cJSON *temp_arr,
                              const char *station_name,
                              int16_t *temp_out)
{
    if (!cJSON_IsArray(temp_arr) || !station_name || station_name[0] == '\0' || !temp_out) {
        return false;
    }
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, temp_arr) {
        if (!cJSON_IsObject(item)) {
            continue;
        }
        const cJSON *place = cJSON_GetObjectItemCaseSensitive(item, "place");
        if (!cJSON_IsString(place) || !place->valuestring) {
            continue;
        }
        if (strcmp(place->valuestring, station_name) == 0) {
            const cJSON *val = cJSON_GetObjectItemCaseSensitive(item, "value");
            if (json_get_int16_range(val, -50, 100, temp_out)) {
                return true;
            }
        }
    }
    return false;
}

bool hk_weather_parse_rhrread(const char *json, size_t len, hk_weather_snapshot_t *snap)
{
    if (!json || len == 0 || !snap) {
        return false;
    }
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }

    const cJSON *temp_obj = cJSON_GetObjectItemCaseSensitive(root, "temperature");
    const cJSON *temp_arr = cJSON_IsObject(temp_obj)
        ? cJSON_GetObjectItemCaseSensitive(temp_obj, "data")
        : NULL;
    const cJSON *rain_obj = cJSON_GetObjectItemCaseSensitive(root, "rainfall");
    const cJSON *rain_arr = cJSON_IsObject(rain_obj)
        ? cJSON_GetObjectItemCaseSensitive(rain_obj, "data")
        : NULL;
    const cJSON *hum_obj = cJSON_GetObjectItemCaseSensitive(root, "humidity");
    const cJSON *hum_arr = cJSON_IsObject(hum_obj)
        ? cJSON_GetObjectItemCaseSensitive(hum_obj, "data")
        : NULL;
    const cJSON *icon_arr = cJSON_GetObjectItemCaseSensitive(root, "icon");

    bool has_any = cJSON_IsArray(temp_arr) || cJSON_IsArray(rain_arr) ||
                   cJSON_IsArray(hum_arr) || cJSON_IsArray(icon_arr);
    if (!has_any) {
        cJSON_Delete(root);
        return false;
    }

    int16_t icon = 0;
    if (cJSON_IsArray(icon_arr) && cJSON_GetArraySize(icon_arr) > 0) {
        int16_t parsed_icon = 0;
        if (json_get_int16_range(cJSON_GetArrayItem(icon_arr, 0), 0, 999, &parsed_icon)) {
            icon = parsed_icon;
        }
    }

    bool has_humidity = false;
    int16_t humidity_pct = 0;
    if (cJSON_IsArray(hum_arr) && cJSON_GetArraySize(hum_arr) > 0) {
        const cJSON *h0 = cJSON_GetArrayItem(hum_arr, 0);
        if (cJSON_IsObject(h0)) {
            const cJSON *hv = cJSON_GetObjectItemCaseSensitive(h0, "value");
            if (json_get_int16_range(hv, 0, 100, &humidity_pct)) {
                has_humidity = true;
            }
        }
    }

    bool has_uv = false;
    int16_t uv_index = 0;
    char uv_desc[sizeof(snap->uv_desc_zh)];
    uv_desc[0] = '\0';
    const cJSON *uv_obj = cJSON_GetObjectItemCaseSensitive(root, "uvindex");
    if (cJSON_IsObject(uv_obj)) {
        const cJSON *uv_arr = cJSON_GetObjectItemCaseSensitive(uv_obj, "data");
        if (cJSON_IsArray(uv_arr) && cJSON_GetArraySize(uv_arr) > 0) {
            const cJSON *u0 = cJSON_GetArrayItem(uv_arr, 0);
            if (cJSON_IsObject(u0)) {
                const cJSON *uv_val = cJSON_GetObjectItemCaseSensitive(u0, "value");
                if (json_get_int16_range(uv_val, 0, 30, &uv_index)) {
                    has_uv = true;
                    const cJSON *uv_desc_j = cJSON_GetObjectItemCaseSensitive(u0, "desc");
                    if (cJSON_IsString(uv_desc_j) && uv_desc_j->valuestring) {
                        copy_utf8(uv_desc, sizeof(uv_desc), uv_desc_j->valuestring);
                    }
                }
            }
        }
    }

    hk_weather_dist_reading_t dists[HK_WEATHER_DISTRICT_COUNT];
    memset(dists, 0, sizeof(dists));

    int16_t hko_temp = 0;
    bool has_hko_temp = find_station_temp(temp_arr, HK_WEATHER_HKO_STATION_ZH, &hko_temp);

    for (uint8_t i = 0; i < HK_WEATHER_DISTRICT_COUNT; i++) {
        const hk_weather_district_info_t *d = hk_weather_db_district(i);
        if (!d) {
            continue;
        }
        int16_t t = 0;
        if (find_station_temp(temp_arr, d->temp_station, &t) ||
            find_station_temp(temp_arr, d->fallback_station, &t)) {
            dists[i].has_temp = true;
            dists[i].temp_c = t;
        } else if (has_hko_temp) {
            dists[i].has_temp = true;
            dists[i].temp_c = hko_temp;
        }
    }

    if (cJSON_IsArray(rain_arr)) {
        const cJSON *item = NULL;
        cJSON_ArrayForEach(item, rain_arr) {
            if (!cJSON_IsObject(item)) {
                continue;
            }
            const cJSON *place = cJSON_GetObjectItemCaseSensitive(item, "place");
            if (!cJSON_IsString(place) || !place->valuestring) {
                continue;
            }
            int idx = hk_weather_db_find_district_by_rain_place(place->valuestring);
            if (idx < 0 || idx >= HK_WEATHER_DISTRICT_COUNT) {
                continue;
            }
            const cJSON *max_j = cJSON_GetObjectItemCaseSensitive(item, "max");
            int16_t mm = 0;
            if (json_get_int16_range(max_j, 0, 2000, &mm)) {
                if (!dists[idx].has_rain || mm > dists[idx].rain_mm) {
                    dists[idx].has_rain = true;
                    dists[idx].rain_mm = mm;
                }
            }
        }
    }

    cJSON_Delete(root);

    snap->has_rhrread = true;
    snap->icon = icon;
    snap->has_humidity = has_humidity;
    snap->humidity_pct = humidity_pct;
    snap->has_uv = has_uv;
    snap->uv_index = uv_index;
    copy_utf8(snap->uv_desc_zh, sizeof(snap->uv_desc_zh), uv_desc);
    memcpy(snap->districts, dists, sizeof(dists));
    snap->has_hko_temp = has_hko_temp;
    snap->hko_temp_c = hko_temp;
    return true;
}

bool hk_weather_parse_warnsum(const char *json, size_t len, hk_weather_snapshot_t *snap)
{
    if (!json || len == 0 || !snap) {
        return false;
    }
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }

    hk_weather_warning_t top[HK_WEATHER_MAX_WARNINGS];
    memset(top, 0, sizeof(top));
    uint8_t count = 0;

    const cJSON *entry = NULL;
    cJSON_ArrayForEach(entry, root) {
        if (!cJSON_IsObject(entry)) {
            continue;
        }
        const char *type_key = entry->string ? entry->string : "";
        const cJSON *action_j = cJSON_GetObjectItemCaseSensitive(entry, "actionCode");
        if (cJSON_IsString(action_j) && action_j->valuestring &&
            equals_ci(action_j->valuestring, "CANCEL")) {
            continue;
        }

        const cJSON *code_j = cJSON_GetObjectItemCaseSensitive(entry, "code");
        const cJSON *name_j = cJSON_GetObjectItemCaseSensitive(entry, "name");
        const char *code_str = (cJSON_IsString(code_j) && code_j->valuestring) ? code_j->valuestring : "";
        const char *name_str = (cJSON_IsString(name_j) && name_j->valuestring) ? name_j->valuestring : "";
        if (code_str[0] == '\0' && type_key[0] == '\0') {
            continue;
        }

        hk_weather_warning_t w;
        memset(&w, 0, sizeof(w));
        const char *label_zh = NULL;
        const char *label_en = NULL;
        uint8_t prio = 40;
        uint8_t sev = 0;
        const char *stored_code = (code_str[0] != '\0') ? code_str : type_key;

        if (hk_weather_db_warning_info(code_str, type_key, &label_zh, &label_en, &prio, &sev)) {
            copy_utf8(w.code, sizeof(w.code), stored_code);
            copy_utf8(w.label_zh, sizeof(w.label_zh), label_zh);
            copy_utf8(w.label_en, sizeof(w.label_en), label_en);
            w.priority = prio;
            w.severity = sev;
        } else {
            copy_utf8(w.code, sizeof(w.code), stored_code);
            copy_utf8(w.label_zh, sizeof(w.label_zh), (name_str[0] != '\0') ? name_str : stored_code);
            copy_utf8(w.label_en, sizeof(w.label_en), stored_code);
            w.priority = prio;
            w.severity = sev;
        }

        uint8_t pos = count;
        while (pos > 0 && w.priority > top[pos - 1].priority) {
            if (pos < HK_WEATHER_MAX_WARNINGS) {
                top[pos] = top[pos - 1];
            }
            pos--;
        }
        if (pos < HK_WEATHER_MAX_WARNINGS) {
            top[pos] = w;
            if (count < HK_WEATHER_MAX_WARNINGS) {
                count++;
            }
        }
    }

    cJSON_Delete(root);

    snap->has_warnsum = true;
    snap->warning_count = count;
    memcpy(snap->warnings, top, sizeof(top));
    return true;
}

static void map_week_labels(const char *week_tc, const char **zh_out, const char **en_out)
{
    static const struct {
        const char *tc;
        const char *zh;
        const char *en;
    } k_days[] = {
        { "星期一", "週一", "Mon" },
        { "星期二", "週二", "Tue" },
        { "星期三", "週三", "Wed" },
        { "星期四", "週四", "Thu" },
        { "星期五", "週五", "Fri" },
        { "星期六", "週六", "Sat" },
        { "星期日", "週日", "Sun" },
        { "星期天", "週日", "Sun" },
    };
    *zh_out = "";
    *en_out = "";
    if (!week_tc || week_tc[0] == '\0') {
        return;
    }
    for (size_t i = 0; i < sizeof(k_days) / sizeof(k_days[0]); i++) {
        if (strcmp(week_tc, k_days[i].tc) == 0) {
            *zh_out = k_days[i].zh;
            *en_out = k_days[i].en;
            return;
        }
    }
    *zh_out = week_tc;
}

static uint8_t map_psr_level(const char *psr)
{
    if (!psr) {
        return 0;
    }
    if (strcmp(psr, "高") == 0) {
        return 4;
    }
    if (strcmp(psr, "中高") == 0) {
        return 3;
    }
    if (strcmp(psr, "中") == 0) {
        return 2;
    }
    if (strcmp(psr, "中低") == 0) {
        return 1;
    }
    return 0;
}

bool hk_weather_parse_fnd(const char *json,
                          size_t len,
                          uint32_t today_yyyymmdd,
                          hk_weather_snapshot_t *snap)
{
    if (!json || len == 0 || !snap) {
        return false;
    }
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }

    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "weatherForecast");
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        return false;
    }

    hk_weather_day_fc_t fc[HK_WEATHER_FORECAST_DAYS];
    memset(fc, 0, sizeof(fc));
    uint8_t count = 0;
    int arr_size = cJSON_GetArraySize(arr);
    int valid_seen = 0;

    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (!cJSON_IsObject(item)) {
            continue;
        }
        const cJSON *date_j = cJSON_GetObjectItemCaseSensitive(item, "forecastDate");
        uint32_t yyyymmdd = 0;
        if (!cJSON_IsString(date_j) || !date_j->valuestring ||
            !parse_yyyymmdd_compact(date_j->valuestring, &yyyymmdd)) {
            continue;
        }
        const cJSON *max_obj = cJSON_GetObjectItemCaseSensitive(item, "forecastMaxtemp");
        const cJSON *min_obj = cJSON_GetObjectItemCaseSensitive(item, "forecastMintemp");
        int16_t max_c = 0;
        int16_t min_c = 0;
        if (!cJSON_IsObject(max_obj) || !cJSON_IsObject(min_obj) ||
            !json_get_int16_range(cJSON_GetObjectItemCaseSensitive(max_obj, "value"), -50, 100, &max_c) ||
            !json_get_int16_range(cJSON_GetObjectItemCaseSensitive(min_obj, "value"), -50, 100, &min_c)) {
            continue;
        }
        valid_seen++;
        if (yyyymmdd <= today_yyyymmdd || count >= HK_WEATHER_FORECAST_DAYS) {
            continue;
        }

        hk_weather_day_fc_t *slot = &fc[count++];
        slot->valid = true;
        slot->yyyymmdd = yyyymmdd;
        slot->min_c = min_c;
        slot->max_c = max_c;

        const cJSON *week_j = cJSON_GetObjectItemCaseSensitive(item, "week");
        const char *week_zh = "";
        const char *week_en = "";
        if (cJSON_IsString(week_j) && week_j->valuestring) {
            map_week_labels(week_j->valuestring, &week_zh, &week_en);
        }
        copy_utf8(slot->week_zh, sizeof(slot->week_zh), week_zh);
        copy_utf8(slot->week_en, sizeof(slot->week_en), week_en);

        const cJSON *icon_j = cJSON_GetObjectItemCaseSensitive(item, "ForecastIcon");
        int16_t icon = 0;
        if (json_get_int16_range(icon_j, 0, 999, &icon)) {
            slot->icon = icon;
        }

        const cJSON *psr_j = cJSON_GetObjectItemCaseSensitive(item, "PSR");
        if (cJSON_IsString(psr_j) && psr_j->valuestring) {
            slot->psr_level = map_psr_level(psr_j->valuestring);
        }
    }

    cJSON_Delete(root);

    if (arr_size > 0 && valid_seen == 0) {
        return false;
    }

    snap->has_fnd = true;
    snap->forecast_count = count;
    memcpy(snap->forecast, fc, sizeof(fc));
    return true;
}

bool hk_weather_parse_srs(const char *json,
                          size_t len,
                          bool is_tomorrow,
                          hk_weather_srs_t *srs)
{
    if (!json || len == 0 || !srs) {
        return false;
    }
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }

    int col_date = 0;
    int col_rise = 1;
    int col_tran = 2;
    int col_set = 3;
    const cJSON *fields = cJSON_GetObjectItemCaseSensitive(root, "fields");
    if (fields != NULL) {
        if (!cJSON_IsArray(fields)) {
            cJSON_Delete(root);
            return false;
        }
        col_date = -1;
        col_rise = -1;
        col_tran = -1;
        col_set = -1;
        int fcount = cJSON_GetArraySize(fields);
        for (int i = 0; i < fcount; i++) {
            const cJSON *f = cJSON_GetArrayItem(fields, i);
            if (!cJSON_IsString(f) || !f->valuestring) {
                continue;
            }
            if (strcmp(f->valuestring, "YYYY-MM-DD") == 0) {
                col_date = i;
            } else if (strcmp(f->valuestring, "RISE") == 0) {
                col_rise = i;
            } else if (strcmp(f->valuestring, "TRAN.") == 0) {
                col_tran = i;
            } else if (strcmp(f->valuestring, "SET") == 0) {
                col_set = i;
            }
        }
    }

    if (col_date < 0 || (is_tomorrow && col_rise < 0) || (!is_tomorrow && col_set < 0)) {
        cJSON_Delete(root);
        return false;
    }

    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsArray(data) || cJSON_GetArraySize(data) < 1) {
        cJSON_Delete(root);
        return false;
    }
    const cJSON *row = cJSON_GetArrayItem(data, 0);
    if (!cJSON_IsArray(row)) {
        cJSON_Delete(root);
        return false;
    }
    int rlen = cJSON_GetArraySize(row);
    if (col_date >= rlen) {
        cJSON_Delete(root);
        return false;
    }

    const cJSON *date_j = cJSON_GetArrayItem(row, col_date);
    uint32_t yyyymmdd = 0;
    if (!cJSON_IsString(date_j) || !date_j->valuestring ||
        !parse_date_hyphen(date_j->valuestring, &yyyymmdd)) {
        cJSON_Delete(root);
        return false;
    }

    int16_t rise_min = -1;
    int16_t transit_min = -1;
    int16_t set_min = -1;

    if (col_rise >= 0 && col_rise < rlen) {
        const cJSON *j = cJSON_GetArrayItem(row, col_rise);
        if (cJSON_IsString(j) && j->valuestring) {
            (void)parse_hhmm(j->valuestring, &rise_min);
        }
    }
    if (col_tran >= 0 && col_tran < rlen) {
        const cJSON *j = cJSON_GetArrayItem(row, col_tran);
        if (cJSON_IsString(j) && j->valuestring) {
            (void)parse_hhmm(j->valuestring, &transit_min);
        }
    }
    if (col_set >= 0 && col_set < rlen) {
        const cJSON *j = cJSON_GetArrayItem(row, col_set);
        if (cJSON_IsString(j) && j->valuestring) {
            (void)parse_hhmm(j->valuestring, &set_min);
        }
    }

    cJSON_Delete(root);

    if (is_tomorrow) {
        if (rise_min < 0) {
            return false;
        }
        srs->has_next_rise = true;
        srs->next_yyyymmdd = yyyymmdd;
        srs->next_rise_min = rise_min;
    } else {
        if (set_min < 0) {
            return false;
        }
        srs->valid = true;
        srs->yyyymmdd = yyyymmdd;
        srs->rise_min = rise_min;
        srs->transit_min = transit_min;
        srs->set_min = set_min;
    }
    return true;
}

void hk_weather_compute_sunset(const hk_weather_srs_t *srs,
                               uint32_t now_yyyymmdd,
                               int16_t now_min_of_day,
                               hk_weather_sunset_state_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->phase = HK_SUNSET_UNAVAILABLE;
    out->rise_min = -1;
    out->transit_min = -1;
    out->set_min = -1;
    out->next_rise_min = -1;

    if (!srs || !srs->valid || srs->set_min < 0 || srs->set_min >= 1440 ||
        now_min_of_day < 0 || now_min_of_day >= 1440) {
        return;
    }
    if (now_yyyymmdd != 0 && srs->yyyymmdd != 0 && now_yyyymmdd != srs->yyyymmdd) {
        return;
    }

    out->rise_min = srs->rise_min;
    out->transit_min = srs->transit_min;
    out->set_min = srs->set_min;
    if (srs->has_next_rise && srs->next_yyyymmdd > srs->yyyymmdd &&
        srs->next_rise_min >= 0 && srs->next_rise_min < 1440) {
        out->next_rise_min = srs->next_rise_min;
    } else {
        out->next_rise_min = srs->rise_min;
    }

    int diff = (int)srs->set_min - (int)now_min_of_day;
    if (diff > 60) {
        out->phase = HK_SUNSET_COUNTDOWN;
        out->mins_remaining = (int16_t)diff;
    } else if (diff >= 1) {
        out->phase = HK_SUNSET_GOLDEN_HOUR;
        out->mins_remaining = (int16_t)diff;
    } else {
        out->phase = HK_SUNSET_AFTER_SET;
        out->mins_remaining = 0;
    }
}

bool hk_weather_get_district_temp(const hk_weather_snapshot_t *snap,
                                  uint8_t district_idx,
                                  int16_t *temp_out)
{
    if (!snap || !temp_out || district_idx >= HK_WEATHER_DISTRICT_COUNT) {
        return false;
    }
    if (snap->districts[district_idx].has_temp) {
        *temp_out = snap->districts[district_idx].temp_c;
        return true;
    }
    if (snap->has_hko_temp) {
        *temp_out = snap->hko_temp_c;
        return true;
    }
    return false;
}

size_t hk_weather_format_speech(const hk_weather_snapshot_t *snap,
                                uint8_t district_idx,
                                uint32_t now_yyyymmdd,
                                int16_t now_min_of_day,
                                char *out,
                                size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';

    size_t eff_cap = (cap > HK_WEATHER_SPEECH_MAX_BYTES + 1u)
        ? (HK_WEATHER_SPEECH_MAX_BYTES + 1u)
        : cap;
    if (!snap || !snap->has_rhrread) {
        copy_utf8(out, eff_cap, "未有天氣資料，請稍後再試。");
        return strlen(out);
    }

    if (district_idx >= HK_WEATHER_DISTRICT_COUNT) {
        district_idx = HK_WEATHER_DEFAULT_DISTRICT;
    }
    const hk_weather_district_info_t *info = hk_weather_db_district(district_idx);
    const char *dist_name = (info && info->name_zh) ? info->name_zh : "香港";
    size_t pos = 0;

    bool ok = true;
    uint8_t warn_count = snap->warning_count;
    if (warn_count > HK_WEATHER_MAX_WARNINGS) {
        warn_count = HK_WEATHER_MAX_WARNINGS;
    }
    if (warn_count > 0) {
        ok = append_utf8_trunc(out, eff_cap, &pos, "注意，而家生效緊");
        uint8_t shown = 0;
        for (uint8_t i = 0; ok && i < warn_count && shown < 2u; i++) {
            const hk_weather_warning_t *w = &snap->warnings[i];
            const char *label = (w->label_zh[0] != '\0') ? w->label_zh : w->code;
            if (label[0] == '\0') {
                continue;
            }
            if (shown > 0) {
                ok = append_utf8_trunc(out, eff_cap, &pos, "、");
            }
            if (ok) {
                ok = append_utf8_trunc(out, eff_cap, &pos, label);
            }
            shown++;
        }
        if (ok) {
            ok = append_utf8_trunc(out, eff_cap, &pos, "。");
        }
    }

    if (ok) {
        ok = append_utf8_trunc(out, eff_cap, &pos, dist_name);
    }
    if (ok) {
        ok = append_utf8_trunc(out, eff_cap, &pos, "而家");
    }
    if (ok) {
        ok = append_utf8_trunc(out, eff_cap, &pos, hk_weather_db_icon_label(snap->icon, true));
    }

    char num[96];
    int16_t temp_c = 0;
    if (ok && hk_weather_get_district_temp(snap, district_idx, &temp_c)) {
        snprintf(num, sizeof(num), "%d度", (int)temp_c);
        ok = append_utf8_trunc(out, eff_cap, &pos, num);
    }
    if (ok && snap->has_humidity) {
        snprintf(num, sizeof(num), "，濕度百分之%d", (int)snap->humidity_pct);
        ok = append_utf8_trunc(out, eff_cap, &pos, num);
    }
    if (ok && snap->has_uv && snap->uv_index > 0) {
        snprintf(num, sizeof(num), "，紫外線%d", (int)snap->uv_index);
        ok = append_utf8_trunc(out, eff_cap, &pos, num);
    }
    if (ok) {
        ok = append_utf8_trunc(out, eff_cap, &pos, "。");
    }

    int16_t rain_mm = snap->districts[district_idx].has_rain
        ? snap->districts[district_idx].rain_mm
        : 0;
    bool high_psr = (snap->has_fnd && snap->forecast_count > 0 &&
                     snap->forecast[0].valid && snap->forecast[0].psr_level >= 3);
    if (ok && rain_mm >= 1) {
        snprintf(num, sizeof(num), "過去一小時有%d毫米雨，記得帶遮。", (int)rain_mm);
        ok = append_utf8_trunc(out, eff_cap, &pos, num);
    } else if (ok && high_psr) {
        ok = append_utf8_trunc(out, eff_cap, &pos, "聽日降雨機會較高，記得帶遮。");
    }

    if (ok) {
        hk_weather_sunset_state_t sun;
        hk_weather_compute_sunset(&snap->srs, now_yyyymmdd, now_min_of_day, &sun);
        if (sun.phase == HK_SUNSET_GOLDEN_HOUR) {
            snprintf(num, sizeof(num), "距離日落仲有%d分鐘，係黃金時刻。", (int)sun.mins_remaining);
            (void)append_utf8_trunc(out, eff_cap, &pos, num);
        } else if (sun.phase == HK_SUNSET_COUNTDOWN && sun.set_min >= 0 && sun.set_min < 1440) {
            snprintf(num, sizeof(num), "今日%02d:%02d日落。",
                     (int)(sun.set_min / 60), (int)(sun.set_min % 60));
            (void)append_utf8_trunc(out, eff_cap, &pos, num);
        } else if (sun.phase == HK_SUNSET_AFTER_SET && sun.next_rise_min >= 0 && sun.next_rise_min < 1440) {
            snprintf(num, sizeof(num), "聽日%02d:%02d日出。",
                     (int)(sun.next_rise_min / 60), (int)(sun.next_rise_min % 60));
            (void)append_utf8_trunc(out, eff_cap, &pos, num);
        }
    }

    return pos;
}

static bool matches_any_phrase(const char *hay,
                               const char *const *utf8_phrases,
                               size_t utf8_count,
                               const char *const *ascii_phrases,
                               size_t ascii_count)
{
    for (size_t i = 0; i < utf8_count; i++) {
        if (strstr(hay, utf8_phrases[i]) != NULL) {
            return true;
        }
    }
    for (size_t i = 0; i < ascii_count; i++) {
        if (contains_word_ci(hay, ascii_phrases[i])) {
            return true;
        }
    }
    return false;
}

static size_t match_token_len(const char *heard, const char *tok)
{
    if (!heard || !tok || tok[0] == '\0') {
        return 0;
    }
    bool is_ascii = ((unsigned char)tok[0] < 0x80u);
    if (is_ascii) {
        return contains_word_ci(heard, tok) ? strlen(tok) : 0;
    }
    return (strstr(heard, tok) != NULL) ? strlen(tok) : 0;
}

static size_t district_match_score(const char *heard, const hk_weather_district_info_t *d)
{
    size_t best = 0;
    size_t n = match_token_len(heard, d->name_zh);
    if (n > best) {
        best = n;
    }
    n = match_token_len(heard, d->name_en);
    if (n > best) {
        best = n;
    }
    if (!d->aliases_csv || d->aliases_csv[0] == '\0') {
        return best;
    }

    const char *p = d->aliases_csv;
    while (*p != '\0') {
        const char *comma = strchr(p, ',');
        const char *end = comma ? comma : (p + strlen(p));
        while (p < end && *p == ' ') {
            p++;
        }
        const char *trim_end = end;
        while (trim_end > p && trim_end[-1] == ' ') {
            trim_end--;
        }
        size_t tlen = (size_t)(trim_end - p);
        if (tlen > 0 && tlen < 64u) {
            char tok[64];
            memcpy(tok, p, tlen);
            tok[tlen] = '\0';
            n = match_token_len(heard, tok);
            if (n > best) {
                best = n;
            }
        }
        if (!comma) {
            break;
        }
        p = comma + 1;
    }
    return best;
}

static bool has_day_prefix_before(const char *hay, const char *pos)
{
    static const char *const k_day_prefixes[] = {
        "今", "聽", "尋", "昨", "前", "後", "呢",
    };
    size_t offset = (size_t)(pos - hay);
    for (size_t i = 0; i < sizeof(k_day_prefixes) / sizeof(k_day_prefixes[0]); i++) {
        size_t plen = strlen(k_day_prefixes[i]);
        if (offset >= plen && memcmp(pos - plen, k_day_prefixes[i], plen) == 0) {
            return true;
        }
    }
    return false;
}

static bool has_genuine_sunset_zh(const char *hay)
{
    static const char *const k_other[] = {
        "日出", "黃昏", "黃金時刻", "黃金時間", "魔幻時刻",
    };
    if (matches_any_phrase(hay, k_other, sizeof(k_other) / sizeof(k_other[0]), NULL, 0)) {
        return true;
    }
    const char *needle = "日落";
    size_t nlen = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        if (!has_day_prefix_before(hay, p)) {
            return true;
        }
        p += nlen;
    }
    return false;
}

void hk_weather_match_voice_query(const char *heard_utf8,
                                  hk_weather_voice_query_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->district_idx = -1;
    if (!heard_utf8 || heard_utf8[0] == '\0') {
        return;
    }

    static const char *const k_transit_zh[] = {
        "巴士", "港鐵", "地鐵", "幾時到", "班車",
    };
    if (matches_any_phrase(heard_utf8,
                           k_transit_zh, sizeof(k_transit_zh) / sizeof(k_transit_zh[0]),
                           NULL, 0)) {
        return;
    }

    static const char *const k_sunset_en[] = {
        "sunset", "sunrise", "golden hour", "magic hour",
    };
    static const char *const k_weather_zh[] = {
        "天氣", "天色", "幾多度", "幾度", "溫度", "氣溫",
        "落雨", "落大雨", "落微雨", "落唔落雨", "有冇雨", "帶遮", "帶唔帶遮", "雨傘", "雨量",
        "濕度", "紫外線", "風球", "打風", "幾號波", "警告", "黑雨", "紅雨", "黃雨",
        "雷暴", "酷熱", "寒冷", "好唔好天", "熱唔熱", "凍唔凍",
    };
    static const char *const k_weather_en[] = {
        "weather", "temp", "rain", "umbrella", "humidity", "uv", "typhoon",
    };

    bool has_sunset = has_genuine_sunset_zh(heard_utf8) ||
                      matches_any_phrase(heard_utf8,
                                         NULL, 0,
                                         k_sunset_en, sizeof(k_sunset_en) / sizeof(k_sunset_en[0]));
    bool has_weather = matches_any_phrase(heard_utf8,
                                          k_weather_zh, sizeof(k_weather_zh) / sizeof(k_weather_zh[0]),
                                          k_weather_en, sizeof(k_weather_en) / sizeof(k_weather_en[0]));
    if (!has_weather && !has_sunset) {
        return;
    }

    out->matched = true;
    out->ask_sunset_only = (has_sunset && !has_weather);

    size_t best_score = 0;
    int8_t best_idx = -1;
    for (uint8_t i = 0; i < HK_WEATHER_DISTRICT_COUNT; i++) {
        const hk_weather_district_info_t *d = hk_weather_db_district(i);
        if (!d) {
            continue;
        }
        size_t score = district_match_score(heard_utf8, d);
        if (score > best_score) {
            best_score = score;
            best_idx = (int8_t)i;
        }
    }
    out->district_idx = best_idx;
}
