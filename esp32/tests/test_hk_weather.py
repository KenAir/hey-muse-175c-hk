# Copyright (c) 2026 Hey-Muse Workshop contributors.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Host C11 (ASan/UBSan) and static contract tests for muse_hk_weather."""
from __future__ import annotations

import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from host_cjson import HOST_CJSON, cjson_dir, complete  # noqa: E402
from host_sanitizers import sanitizer_flags  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
COMP = ROOT / "components" / "muse_hk_weather"
FAKES = ROOT / "tests" / "hk_fakes"


def find_cc() -> list[str] | None:
    env_cc = os.environ.get("CC")
    if env_cc:
        parts = shlex.split(env_cc)
        if parts and shutil.which(parts[0]):
            return parts
        return None
    for candidate in ("cc", "gcc", "clang"):
        if shutil.which(candidate):
            return [candidate]
    return None


HARNESS_C = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "hk_weather_config.h"
#include "hk_weather_console.h"
#include "hk_weather_db.h"
#include "hk_weather_parse.h"

extern void hk_fake_nvs_reset(void);

static char s_captured[4096];
static int s_write_calls = 0;
static int s_refresh_calls = 0;
static int s_speak_calls = 0;
static int s_speak_last_district = -99;
static int s_goto_calls = 0;
static hk_weather_snapshot_t s_mock_snap;
static int64_t s_mock_now_ms = 0;

static bool capture_write(const char *s)
{
    s_write_calls++;
    size_t n = strlen(s);
    assert(n < sizeof(s_captured));
    memcpy(s_captured, s, n + 1);
    return true;
}

static void on_refresh(void) { s_refresh_calls++; }
static bool on_speak(int district_idx)
{
    s_speak_calls++;
    s_speak_last_district = district_idx;
    return true;
}
static void on_goto(void) { s_goto_calls++; }
static void on_get_snapshot(hk_weather_snapshot_t *out, int64_t *now_ms_out)
{
    if (out) {
        *out = s_mock_snap;
    }
    if (now_ms_out) {
        *now_ms_out = s_mock_now_ms;
    }
}

static bool is_valid_utf8(const char *s)
{
    if (!s) {
        return false;
    }
    const unsigned char *p = (const unsigned char *)s;
    while (*p != '\0') {
        if (*p < 0x80u) {
            p += 1;
        } else if ((*p & 0xE0u) == 0xC0u) {
            if (*p < 0xC2u || (p[1] & 0xC0u) != 0x80u) {
                return false;
            }
            p += 2;
        } else if ((*p & 0xF0u) == 0xE0u) {
            if ((p[1] & 0xC0u) != 0x80u || (p[2] & 0xC0u) != 0x80u) {
                return false;
            }
            p += 3;
        } else if ((*p & 0xF8u) == 0xF0u) {
            if (*p > 0xF4u ||
                (p[1] & 0xC0u) != 0x80u ||
                (p[2] & 0xC0u) != 0x80u ||
                (p[3] & 0xC0u) != 0x80u) {
                return false;
            }
            p += 4;
        } else {
            return false;
        }
    }
    return true;
}

static void test_db(void)
{
    uint8_t idx_buf[HK_WEATHER_DISTRICT_COUNT];
    uint8_t n_hki = hk_weather_db_region_districts(HK_REGION_HKI, idx_buf, sizeof(idx_buf));
    uint8_t n_kln = hk_weather_db_region_districts(HK_REGION_KLN, idx_buf, sizeof(idx_buf));
    uint8_t n_nt  = hk_weather_db_region_districts(HK_REGION_NT, idx_buf, sizeof(idx_buf));
    assert(n_hki == 4 && n_kln == 5 && n_nt == 9);
    assert(n_hki + n_kln + n_nt == HK_WEATHER_DISTRICT_COUNT);

    for (uint8_t i = 0; i < HK_WEATHER_DISTRICT_COUNT; i++) {
        const hk_weather_district_info_t *d = hk_weather_db_district(i);
        assert(d != NULL && d->idx == i);
        assert(d->name_zh != NULL && d->name_zh[0] != '\0');
        assert(d->name_en != NULL && d->name_en[0] != '\0');
        assert(d->temp_station != NULL && d->temp_station[0] != '\0');
        assert(hk_weather_db_find_district_by_rain_place(d->name_zh) == (int)i);
    }
    assert(hk_weather_db_district(HK_WEATHER_DISTRICT_COUNT) == NULL);

    const hk_weather_district_info_t *def_d = hk_weather_db_district(HK_WEATHER_DEFAULT_DISTRICT);
    assert(def_d != NULL);
    assert(strcmp(def_d->name_zh, "油尖旺") == 0);
    assert(strcmp(def_d->temp_station, "香港天文台") == 0);

    for (int code = 50; code <= 93; code++) {
        const char *zh = hk_weather_db_icon_label(code, true);
        const char *en = hk_weather_db_icon_label(code, false);
        assert(zh != NULL && zh[0] != '\0');
        assert(en != NULL && en[0] != '\0');
    }

    uint8_t p_tc10 = 0, p_wrainb = 0, p_tc8ne = 0, p_wrainr = 0, p_wts = 0, p_whot = 0;
    assert(hk_weather_db_warning_info("TC10", "WTCSGNL", NULL, NULL, &p_tc10, NULL));
    assert(hk_weather_db_warning_info("WRAINB", "WRAIN", NULL, NULL, &p_wrainb, NULL));
    assert(hk_weather_db_warning_info("TC8NE", "WTCSGNL", NULL, NULL, &p_tc8ne, NULL));
    assert(hk_weather_db_warning_info("WRAINR", "WRAIN", NULL, NULL, &p_wrainr, NULL));
    assert(hk_weather_db_warning_info("WTS", "WTS", NULL, NULL, &p_wts, NULL));
    assert(hk_weather_db_warning_info("WHOT", "WHOT", NULL, NULL, &p_whot, NULL));
    assert(p_tc10 > p_wrainb && p_wrainb > p_tc8ne &&
           p_tc8ne > p_wrainr && p_wrainr > p_wts && p_wts > p_whot);

    uint8_t p_wtmw = 0, s_wtmw = 0, p_wl = 0, s_wl = 0, p_wfntsa = 0, s_wfntsa = 0;
    assert(hk_weather_db_warning_info("WTMW", "WTMW", NULL, NULL, &p_wtmw, &s_wtmw));
    assert(hk_weather_db_warning_info("WL", "WL", NULL, NULL, &p_wl, &s_wl));
    assert(hk_weather_db_warning_info("WFNTSA", "WFNTSA", NULL, NULL, &p_wfntsa, &s_wfntsa));
    assert(p_wtmw > p_whot && s_wtmw == 2);
    assert(p_wl > p_whot && s_wl == 1);
    assert(p_wfntsa > p_whot && s_wfntsa == 1);
}

static void test_parse_rhrread_day_and_night(void)
{
    const char *day_json =
        "{"
        "\"rainfall\":{\"data\":["
        "{\"unit\":\"mm\",\"place\":\"中西區\",\"max\":0,\"main\":\"FALSE\"},"
        "{\"unit\":\"mm\",\"place\":\"油尖旺\",\"max\":3,\"main\":\"TRUE\"},"
        "{\"unit\":\"mm\",\"place\":\"沙田\",\"max\":12,\"main\":\"TRUE\"},"
        "{\"unit\":\"mm\",\"place\":\"西貢\",\"max\":1,\"main\":\"FALSE\"}"
        "]},"
        "\"icon\":[54,65],"
        "\"uvindex\":{\"data\":[{\"place\":\"京士柏\",\"value\":6,\"desc\":\"高\"}]},"
        "\"temperature\":{\"data\":["
        "{\"place\":\"香港公園\",\"value\":24,\"unit\":\"C\"},"
        "{\"place\":\"香港天文台\",\"value\":26,\"unit\":\"C\"},"
        "{\"place\":\"將軍澳\",\"value\":25,\"unit\":\"C\"}"
        "]},"
        "\"humidity\":{\"data\":[{\"unit\":\"percent\",\"value\":78,\"place\":\"香港天文台\"}]}"
        "}";

    hk_weather_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    assert(hk_weather_parse_rhrread(day_json, strlen(day_json), &snap));
    assert(snap.has_rhrread);
    assert(snap.icon == 54);
    assert(snap.has_humidity && snap.humidity_pct == 78);
    assert(snap.has_uv && snap.uv_index == 6);
    assert(strcmp(snap.uv_desc_zh, "高") == 0);
    assert(snap.has_hko_temp && snap.hko_temp_c == 26);

    int16_t t = -100;
    assert(hk_weather_get_district_temp(&snap, 0, &t) && t == 24);  /* 香港公園 -> 中西區 */
    assert(hk_weather_get_district_temp(&snap, 4, &t) && t == 26);  /* 香港天文台 -> 油尖旺 */
    assert(hk_weather_get_district_temp(&snap, 16, &t) && t == 25); /* 將軍澳 -> 西貢 */
    assert(snap.districts[0].has_rain && snap.districts[0].rain_mm == 0);
    assert(snap.districts[4].has_rain && snap.districts[4].rain_mm == 3);
    assert(snap.districts[15].has_rain && snap.districts[15].rain_mm == 12);
    assert(snap.districts[16].has_rain && snap.districts[16].rain_mm == 1);

    /* Nighttime: uvindex is empty string, 將軍澳 missing so 西貢 falls back to 西貢 station. */
    const char *night_json =
        "{"
        "\"rainfall\":{\"data\":[{\"unit\":\"mm\",\"place\":\"西貢\",\"max\":0,\"main\":\"FALSE\"}]},"
        "\"icon\":[76],"
        "\"uvindex\":\"\","
        "\"temperature\":{\"data\":["
        "{\"place\":\"香港天文台\",\"value\":21,\"unit\":\"C\"},"
        "{\"place\":\"西貢\",\"value\":19,\"unit\":\"C\"}"
        "]},"
        "\"humidity\":{\"data\":[{\"unit\":\"percent\",\"value\":82,\"place\":\"香港天文台\"}]}"
        "}";
    assert(hk_weather_parse_rhrread(night_json, strlen(night_json), &snap));
    assert(!snap.has_uv && snap.uv_index == 0 && snap.uv_desc_zh[0] == '\0');
    assert(snap.icon == 76);
    assert(hk_weather_get_district_temp(&snap, 16, &t) && t == 19);

    /* Both primary (將軍澳) and fallback (西貢) missing -> falls back to 香港天文台. */
    const char *hko_only_json =
        "{"
        "\"icon\":[60],"
        "\"uvindex\":\"\","
        "\"temperature\":{\"data\":[{\"place\":\"香港天文台\",\"value\":20,\"unit\":\"C\"}]}"
        "}";
    assert(hk_weather_parse_rhrread(hko_only_json, strlen(hko_only_json), &snap));
    assert(hk_weather_get_district_temp(&snap, 16, &t) && t == 20);
}

static void test_parse_warnsum(void)
{
    hk_weather_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));

    const char *empty_json = "{}";
    assert(hk_weather_parse_warnsum(empty_json, strlen(empty_json), &snap));
    assert(snap.has_warnsum && snap.warning_count == 0);

    const char *multi_json =
        "{"
        "\"WRAIN\":{\"name\":\"紅色暴雨警告信號\",\"code\":\"WRAINR\",\"actionCode\":\"ISSUE\"},"
        "\"WTCSGNL\":{\"name\":\"八號東北烈風或暴風信號\",\"code\":\"TC8NE\",\"actionCode\":\"ISSUE\"},"
        "\"WHOT\":{\"name\":\"酷熱天氣警告\",\"code\":\"WHOT\",\"actionCode\":\"CANCEL\"}"
        "}";
    assert(hk_weather_parse_warnsum(multi_json, strlen(multi_json), &snap));
    assert(snap.has_warnsum && snap.warning_count == 2);
    assert(strcmp(snap.warnings[0].code, "TC8NE") == 0);
    assert(strcmp(snap.warnings[1].code, "WRAINR") == 0);

    /* More than HK_WEATHER_MAX_WARNINGS active warnings: highest priorities win before capping. */
    const char *overflow_json =
        "{"
        "\"WFIRE\":{\"name\":\"黃色火災危險警告\",\"code\":\"WFIREY\",\"actionCode\":\"ISSUE\"},"
        "\"WHOT\":{\"name\":\"酷熱天氣警告\",\"code\":\"WHOT\",\"actionCode\":\"ISSUE\"},"
        "\"WTS\":{\"name\":\"雷暴警告\",\"code\":\"WTS\",\"actionCode\":\"ISSUE\"},"
        "\"WRAIN\":{\"name\":\"黑色暴雨警告信號\",\"code\":\"WRAINB\",\"actionCode\":\"ISSUE\"},"
        "\"WTCSGNL\":{\"name\":\"十號颶風信號\",\"code\":\"TC10\",\"actionCode\":\"ISSUE\"},"
        "\"WMSGNL\":{\"name\":\"強烈季候風信號\",\"code\":\"WMSGNL\",\"actionCode\":\"ISSUE\"}"
        "}";
    assert(hk_weather_parse_warnsum(overflow_json, strlen(overflow_json), &snap));
    assert(snap.warning_count == HK_WEATHER_MAX_WARNINGS);
    assert(strcmp(snap.warnings[0].code, "TC10") == 0);
    assert(strcmp(snap.warnings[1].code, "WRAINB") == 0);
    assert(strcmp(snap.warnings[2].code, "WTS") == 0);
    assert(strcmp(snap.warnings[3].code, "WHOT") == 0);
}

static void test_parse_fnd(void)
{
    const char *fnd_json =
        "{\"weatherForecast\":["
        "{\"forecastDate\":\"20261229\",\"week\":\"星期二\",\"forecastMaxtemp\":{\"value\":22},\"forecastMintemp\":{\"value\":17},\"ForecastIcon\":51,\"PSR\":\"低\"},"
        "{\"forecastDate\":\"20261230\",\"week\":\"星期三\",\"forecastMaxtemp\":{\"value\":21},\"forecastMintemp\":{\"value\":16},\"ForecastIcon\":54,\"PSR\":\"高\"},"
        "{\"forecastDate\":\"20261231\",\"week\":\"星期四\",\"forecastMaxtemp\":{\"value\":20},\"forecastMintemp\":{\"value\":15},\"ForecastIcon\":62,\"PSR\":\"中高\"},"
        "{\"forecastDate\":\"20270101\",\"week\":\"星期五\",\"forecastMaxtemp\":{\"value\":19},\"forecastMintemp\":{\"value\":14},\"ForecastIcon\":60,\"PSR\":\"中\"},"
        "{\"forecastDate\":\"20270102\",\"week\":\"星期六\",\"forecastMaxtemp\":{\"value\":18},\"forecastMintemp\":{\"value\":13},\"ForecastIcon\":50,\"PSR\":\"中低\"}"
        "]}";
    hk_weather_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    assert(hk_weather_parse_fnd(fnd_json, strlen(fnd_json), 20261229u, &snap));
    assert(snap.has_fnd && snap.forecast_count == 3);
    assert(snap.forecast[0].valid && snap.forecast[0].yyyymmdd == 20261230u);
    assert(strcmp(snap.forecast[0].week_zh, "週三") == 0);
    assert(strcmp(snap.forecast[0].week_en, "Wed") == 0);
    assert(snap.forecast[0].max_c == 21 && snap.forecast[0].min_c == 16);
    assert(snap.forecast[0].icon == 54 && snap.forecast[0].psr_level == 4);
    assert(snap.forecast[1].psr_level == 3);
    assert(strcmp(snap.forecast[1].week_zh, "週四") == 0);
    assert(snap.forecast[2].yyyymmdd == 20270101u);

    const char *psr_all =
        "{\"weatherForecast\":["
        "{\"forecastDate\":\"20261230\",\"week\":\"星期三\",\"forecastMaxtemp\":{\"value\":20},\"forecastMintemp\":{\"value\":15},\"ForecastIcon\":50,\"PSR\":\"中\"},"
        "{\"forecastDate\":\"20261231\",\"week\":\"星期四\",\"forecastMaxtemp\":{\"value\":20},\"forecastMintemp\":{\"value\":15},\"ForecastIcon\":50,\"PSR\":\"中低\"},"
        "{\"forecastDate\":\"20270101\",\"week\":\"星期五\",\"forecastMaxtemp\":{\"value\":20},\"forecastMintemp\":{\"value\":15},\"ForecastIcon\":50,\"PSR\":\"低\"}"
        "]}";
    assert(hk_weather_parse_fnd(psr_all, strlen(psr_all), 20261229u, &snap));
    assert(snap.forecast_count == 3);
    assert(snap.forecast[0].psr_level == 2);
    assert(snap.forecast[1].psr_level == 1);
    assert(snap.forecast[2].psr_level == 0);
}

static void test_parse_srs_and_golden_hour(void)
{
    hk_weather_srs_t srs;
    memset(&srs, 0, sizeof(srs));

    const char *today_srs =
        "{\"fields\":[\"YYYY-MM-DD\",\"RISE\",\"TRAN.\",\"SET\"],"
        "\"data\":[[\"2026-12-29\",\"07:02\",\"12:25\",\"17:49\"]]}";
    assert(hk_weather_parse_srs(today_srs, strlen(today_srs), false, &srs));
    assert(srs.valid && srs.yyyymmdd == 20261229u);
    assert(srs.rise_min == 422 && srs.transit_min == 745 && srs.set_min == 1069);

    hk_weather_sunset_state_t st;
    hk_weather_compute_sunset(&srs, 20261229u, 960, &st); /* 16:00 */
    assert(st.phase == HK_SUNSET_COUNTDOWN && st.mins_remaining == 109);

    hk_weather_compute_sunset(&srs, 20261229u, 1009, &st); /* 16:49 */
    assert(st.phase == HK_SUNSET_GOLDEN_HOUR && st.mins_remaining == 60);

    hk_weather_compute_sunset(&srs, 20261229u, 1068, &st); /* 17:48 */
    assert(st.phase == HK_SUNSET_GOLDEN_HOUR && st.mins_remaining == 1);

    hk_weather_compute_sunset(&srs, 20261229u, 1069, &st); /* 17:49, no next_rise -> fallback to rise_min */
    assert(st.phase == HK_SUNSET_AFTER_SET && st.next_rise_min == 422);

    const char *tmr_srs =
        "{\"fields\":[\"YYYY-MM-DD\",\"RISE\",\"TRAN.\",\"SET\"],"
        "\"data\":[[\"2026-12-30\",\"07:03\",\"12:26\",\"17:50\"]]}";
    assert(hk_weather_parse_srs(tmr_srs, strlen(tmr_srs), true, &srs));
    assert(srs.has_next_rise && srs.next_yyyymmdd == 20261230u && srs.next_rise_min == 423);

    hk_weather_compute_sunset(&srs, 20261229u, 1069, &st);
    assert(st.phase == HK_SUNSET_AFTER_SET && st.next_rise_min == 423);

    /* Stale next_yyyymmdd <= srs.yyyymmdd must fall back to rise_min. */
    srs.next_yyyymmdd = 20261229u;
    hk_weather_compute_sunset(&srs, 20261229u, 1069, &st);
    assert(st.phase == HK_SUNSET_AFTER_SET && st.next_rise_min == 422);
    srs.next_yyyymmdd = 20261228u;
    hk_weather_compute_sunset(&srs, 20261229u, 1069, &st);
    assert(st.phase == HK_SUNSET_AFTER_SET && st.next_rise_min == 422);

    hk_weather_compute_sunset(&srs, 20261230u, 960, &st);
    assert(st.phase == HK_SUNSET_UNAVAILABLE);
}

static void test_malformed_json(void)
{
    hk_weather_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    snap.has_rhrread = true;
    snap.icon = 50;
    snap.has_hko_temp = true;
    snap.hko_temp_c = 25;
    snap.has_warnsum = true;
    snap.warning_count = 1;
    strcpy(snap.warnings[0].code, "WTS");
    snap.has_fnd = true;
    snap.forecast_count = 1;
    snap.forecast[0].valid = true;
    snap.forecast[0].yyyymmdd = 20261230u;
    snap.srs.valid = true;
    snap.srs.yyyymmdd = 20261229u;
    snap.srs.rise_min = 422;
    snap.srs.set_min = 1069;

    const char *bad_cases[] = { "", "{bad", "[]", "null", "123", "{}" };
    for (size_t i = 0; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
        const char *s = bad_cases[i];
        size_t n = strlen(s);
        assert(!hk_weather_parse_rhrread(s, n, &snap));
        assert(!hk_weather_parse_fnd(s, n, 20261229u, &snap));
        assert(!hk_weather_parse_srs(s, n, false, &snap.srs));
        if (strcmp(s, "{}") != 0) {
            assert(!hk_weather_parse_warnsum(s, n, &snap));
        }
    }
    assert(!hk_weather_parse_rhrread(NULL, 10, &snap));
    assert(!hk_weather_parse_rhrread("{\"icon\":[50]}", 0, &snap));
    assert(!hk_weather_parse_warnsum(NULL, 0, &snap));
    assert(!hk_weather_parse_fnd(NULL, 0, 20261229u, &snap));
    assert(!hk_weather_parse_srs(NULL, 0, false, &snap.srs));

    /* Oversized string in warnsum must truncate safely without corrupting state. */
    char huge[600];
    memset(huge, 'A', sizeof(huge));
    memcpy(huge, "{\"X\":{\"code\":\"", 14);
    memcpy(huge + sizeof(huge) - 30, "\",\"actionCode\":\"ISSUE\"}}", 25);
    huge[sizeof(huge) - 5] = '\0';
    hk_weather_snapshot_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    assert(hk_weather_parse_warnsum(huge, strlen(huge), &tmp));
    assert(tmp.warning_count == 1);
    assert(strlen(tmp.warnings[0].code) < sizeof(tmp.warnings[0].code));

    /* Original snapshot must remain intact after failed parses. */
    assert(snap.has_rhrread && snap.icon == 50 && snap.hko_temp_c == 25);
    assert(snap.has_warnsum && snap.warning_count == 1 && strcmp(snap.warnings[0].code, "WTS") == 0);
    assert(snap.has_fnd && snap.forecast_count == 1 && snap.forecast[0].yyyymmdd == 20261230u);
    assert(snap.srs.valid && snap.srs.set_min == 1069);
}

static void test_speech_and_voice_query(void)
{
    hk_weather_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    snap.has_rhrread = true;
    snap.icon = 54;
    snap.has_humidity = true;
    snap.humidity_pct = 80;
    snap.has_uv = true;
    snap.uv_index = 6;
    snap.has_hko_temp = true;
    snap.hko_temp_c = 25;
    snap.districts[4].has_temp = true;
    snap.districts[4].temp_c = 25;
    snap.districts[4].has_rain = true;
    snap.districts[4].rain_mm = 2;
    snap.warning_count = 1;
    strcpy(snap.warnings[0].code, "WRAINR");
    strcpy(snap.warnings[0].label_zh, "紅雨");
    snap.srs.valid = true;
    snap.srs.yyyymmdd = 20261229u;
    snap.srs.rise_min = 422;
    snap.srs.transit_min = 745;
    snap.srs.set_min = 1069;

    char speech[512];
    size_t n = hk_weather_format_speech(&snap, 4, 20261229u, 1044, speech, sizeof(speech));
    assert(n == strlen(speech) && n > 0 && n <= 320);
    assert(is_valid_utf8(speech));
    assert(strstr(speech, "紅雨") != NULL);
    assert(strstr(speech, "帶遮") != NULL);
    assert(strstr(speech, "黃金時刻") != NULL);

    /* High PSR umbrella advice when rain_mm == 0. */
    snap.warning_count = 0;
    snap.districts[4].rain_mm = 0;
    snap.has_fnd = true;
    snap.forecast_count = 1;
    snap.forecast[0].valid = true;
    snap.forecast[0].psr_level = 4;
    n = hk_weather_format_speech(&snap, 4, 20261229u, 960, speech, sizeof(speech));
    assert(n <= 320 && is_valid_utf8(speech));
    assert(strstr(speech, "帶遮") != NULL);

    /* Small buffer truncation must remain valid UTF-8 and stop before trailing ASCII fragments. */
    char tiny[20];
    size_t tn = hk_weather_format_speech(&snap, 4, 20261229u, 1044, tiny, sizeof(tiny));
    assert(tn == strlen(tiny) && tn < sizeof(tiny));
    assert(is_valid_utf8(tiny));
    assert(strcmp(tiny, "油尖旺而家驟") == 0);

    /* Voice query matcher. */
    hk_weather_voice_query_t q;
    hk_weather_match_voice_query("今日天色點", &q);
    assert(q.matched && q.district_idx == -1 && !q.ask_sunset_only);

    hk_weather_match_voice_query("沙田幾多度", &q);
    assert(q.matched && q.district_idx == 15 && !q.ask_sunset_only);

    hk_weather_match_voice_query("尖沙咀要唔要帶遮", &q);
    assert(q.matched && q.district_idx == 4 && !q.ask_sunset_only);

    hk_weather_match_voice_query("今日幾點日落", &q);
    assert(q.matched && q.district_idx == -1 && q.ask_sunset_only);

    hk_weather_match_voice_query("黃金時間幾點", &q);
    assert(q.matched && q.district_idx == -1 && q.ask_sunset_only);

    hk_weather_match_voice_query("聽日打風嗎", &q);
    assert(q.matched && !q.ask_sunset_only);

    hk_weather_match_voice_query("掛幾號波", &q);
    assert(q.matched && !q.ask_sunset_only);

    hk_weather_match_voice_query("出門帶唔帶遮", &q);
    assert(q.matched && !q.ask_sunset_only);

    /* Cantonese day-prefix + 落 collision regressions. */
    hk_weather_match_voice_query("今日落街食飯", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("聽日落去尖沙咀", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("聽日落大雨", &q);
    assert(q.matched && !q.ask_sunset_only);

    hk_weather_match_voice_query("今日落微雨", &q);
    assert(q.matched && !q.ask_sunset_only);

    hk_weather_match_voice_query("今日落完雨幾點日落", &q);
    assert(q.matched);

    /* Transit negative guards (including mixed weather + transit utterances). */
    hk_weather_match_voice_query("268X 幾時到", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("港鐵去旺角", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("落雨巴士幾時到", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("黑雨港鐵有冇開", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("黃昏班車幾時到", &q);
    assert(!q.matched);

    hk_weather_match_voice_query("落雨地鐵幾時到", &q);
    assert(!q.matched);
}

static void test_config_and_console(void)
{
    hk_fake_nvs_reset();
    hk_weather_config_host_reset();
    assert(hk_weather_config_init() == ESP_OK);
    assert(hk_weather_config_get_district() == HK_WEATHER_DEFAULT_DISTRICT);

    memset(&s_mock_snap, 0, sizeof(s_mock_snap));
    s_mock_snap.has_rhrread = true;
    s_mock_snap.rhrread_fetched_ms = 10000;
    s_mock_now_ms = 70000;
    s_mock_snap.has_humidity = true;
    s_mock_snap.humidity_pct = 75;
    s_mock_snap.has_uv = true;
    s_mock_snap.uv_index = 5;
    s_mock_snap.districts[HK_WEATHER_DEFAULT_DISTRICT].has_temp = true;
    s_mock_snap.districts[HK_WEATHER_DEFAULT_DISTRICT].temp_c = 24;
    s_mock_snap.districts[HK_WEATHER_DEFAULT_DISTRICT].has_rain = true;
    s_mock_snap.districts[HK_WEATHER_DEFAULT_DISTRICT].rain_mm = 0;
    s_mock_snap.srs.valid = true;
    s_mock_snap.srs.set_min = 1069;
    s_mock_snap.warning_count = 2;
    strcpy(s_mock_snap.warnings[0].code, "TC8NE");
    strcpy(s_mock_snap.warnings[0].label_zh, "8號風球");
    /* warnings[1] intentionally left empty to verify empty-warning skip guard */

    hk_weather_console_ops_t ops = {
        .on_refresh = on_refresh,
        .on_speak = on_speak,
        .on_goto_screen = on_goto,
        .get_snapshot = on_get_snapshot,
    };
    hk_weather_console_set_ops(&ops);
    hk_weather_console_set_write_cb(capture_write);

    const char *res = "sentinel";
    assert(!hk_weather_console_command("voice.status", NULL, &res));

    assert(hk_weather_console_command("weather.status", NULL, &res));
    assert(res != NULL && strcmp(res, "ok") == 0 && s_write_calls == 1);
    assert(strncmp(s_captured, "@weather ", 9) == 0);
    cJSON *j = cJSON_Parse(s_captured + 9);
    assert(j != NULL);
    assert(cJSON_GetObjectItemCaseSensitive(j, "district_idx")->valueint == HK_WEATHER_DEFAULT_DISTRICT);
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(j, "district")->valuestring, "油尖旺") == 0);
    assert(cJSON_GetObjectItemCaseSensitive(j, "temp_c")->valueint == 24);
    assert(cJSON_GetObjectItemCaseSensitive(j, "humidity")->valueint == 75);
    assert(cJSON_GetObjectItemCaseSensitive(j, "uv")->valueint == 5);
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(j, "sunset")->valuestring, "17:49") == 0);
    assert(cJSON_GetObjectItemCaseSensitive(j, "age_s")->valueint == 60);
    cJSON *warns = cJSON_GetObjectItemCaseSensitive(j, "warnings");
    assert(cJSON_IsArray(warns) && cJSON_GetArraySize(warns) == 1);
    assert(strcmp(cJSON_GetArrayItem(warns, 0)->valuestring, "TC8NE") == 0);
    cJSON_Delete(j);

    assert(hk_weather_console_command("weather.district", "15", &res) && strcmp(res, "ok") == 0);
    assert(hk_weather_config_get_district() == 15);
    assert(hk_weather_console_command("weather.district", "99", &res) && strncmp(res, "error:", 6) == 0);

    hk_weather_config_host_reset();
    assert(hk_weather_config_init() == ESP_OK);
    assert(hk_weather_config_get_district() == 15);

    assert(hk_weather_console_command("weather.refresh", NULL, &res) && strcmp(res, "ok") == 0 && s_refresh_calls == 1);
    assert(hk_weather_console_command("weather.speak", NULL, &res) && strcmp(res, "ok") == 0 && s_speak_calls == 1 && s_speak_last_district == -1);
    assert(hk_weather_console_command("weather.speak", "0", &res) && strcmp(res, "ok") == 0 && s_speak_calls == 2 && s_speak_last_district == 0);
    assert(hk_weather_console_command("weather.goto", NULL, &res) && strcmp(res, "ok") == 0 && s_goto_calls == 1);
    assert(hk_weather_console_command("weather.reset", NULL, &res) && strcmp(res, "ok") == 0);
    assert(hk_weather_config_get_district() == HK_WEATHER_DEFAULT_DISTRICT);
    assert(hk_weather_console_command("weather.bogus", NULL, &res) && strncmp(res, "error:", 6) == 0);
}

int main(void)
{
    test_db();
    test_parse_rhrread_day_and_night();
    test_parse_warnsum();
    test_parse_fnd();
    test_parse_srs_and_golden_hour();
    test_malformed_json();
    test_speech_and_voice_query();
    test_config_and_console();
    printf("ALL HK WEATHER HOST C TESTS PASSED\n");
    return 0;
}
"""


class HkWeatherStaticContractTest(unittest.TestCase):
    def test_component_files_and_idf_requires(self) -> None:
        cmake = (COMP / "CMakeLists.txt").read_text(encoding="utf-8")
        for fname in (
            '"hk_weather_db.c"',
            '"hk_weather_config.c"',
            '"hk_weather_parse.c"',
            '"hk_weather_console.c"',
            '"hk_weather_net.c"',
            '"hk_weather_ui.c"',
            '"hk_weather.c"',
        ):
            self.assertIn(fname, cmake)
        self.assertIn("REQUIRES nvs_flash cjson freertos muse", cmake)
        self.assertNotIn("muse_hk_transit", cmake)

        kconfig = (COMP / "Kconfig").read_text(encoding="utf-8")
        self.assertIn("config MUSE_HK_WEATHER", kconfig)
        self.assertIn("depends on MUSE_ENABLED", kconfig)

    def test_no_efuse_or_transit_dependency(self) -> None:
        forbidden_raw = (
            "nvs_flash_secure_init",
            "esp_efuse",
            "nvs_sec_cfg",
            "CONFIG_NVS_ENCRYPTION",
            "CONFIG_SECURE_FLASH_ENC_ENABLED",
            "CONFIG_SECURE_BOOT",
        )
        forbidden_code = (
            "hk_transit_",
            "muse_hk_transit",
        )
        comment_re = re.compile(
            r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*',
            re.DOTALL,
        )
        for path in sorted(COMP.rglob("*")):
            if path.suffix not in (".c", ".h", ".txt") and path.name != "Kconfig":
                continue
            text = path.read_text(encoding="utf-8")
            for term in forbidden_raw:
                self.assertNotIn(term, text, f"{path.name} contains forbidden {term}")
            code = (
                comment_re.sub(
                    lambda m: m.group(0) if m.group(0)[0] in ('"', "'") else "",
                    text,
                )
                if path.suffix in (".c", ".h")
                else text
            )
            for term in forbidden_code:
                self.assertNotIn(term, code, f"{path.name} contains forbidden {term}")

    def test_console_ca_and_parser_contracts(self) -> None:
        console_c = (COMP / "hk_weather_console.c").read_text(encoding="utf-8")
        self.assertIn("fwrite(", console_c)
        self.assertIn("fflush(stdout)", console_c)
        self.assertNotIn("muse_console_write(", console_c)

        ca_h = (COMP / "hk_weather_ca.h").read_text(encoding="utf-8")
        self.assertIn("BEGIN CERTIFICATE", ca_h)

        parse_h = (COMP / "include" / "hk_weather_parse.h").read_text(encoding="utf-8")
        for fn in (
            "hk_weather_parse_rhrread",
            "hk_weather_parse_warnsum",
            "hk_weather_parse_fnd",
            "hk_weather_parse_srs",
            "hk_weather_compute_sunset",
            "hk_weather_get_district_temp",
            "hk_weather_format_speech",
            "hk_weather_match_voice_query",
        ):
            self.assertIn(fn, parse_h)

        parse_c = (COMP / "hk_weather_parse.c").read_text(encoding="utf-8")
        self.assertIn("cJSON_ParseWithLength(", parse_c)
        self.assertNotIn("cJSON_Parse(", parse_c)


class HkWeatherHostCUnitTest(unittest.TestCase):
    def test_compile_and_run_with_sanitizers(self) -> None:
        cc = find_cc()
        if not cc:
            if os.environ.get("CI"):
                self.fail("No C compiler available in CI")
            self.skipTest("No host C compiler (cc/gcc/clang) found on PATH")
        cj_dir = cjson_dir()
        if not cj_dir or not complete(cj_dir):
            if os.environ.get("CI"):
                self.fail("cJSON source not available in CI")
            self.skipTest("cJSON source not found locally (set CJSON_SOURCE_DIR)")

        with tempfile.TemporaryDirectory(prefix="hk_weather_test_") as td:
            td_path = Path(td)
            harness = td_path / "harness.c"
            harness.write_text(HARNESS_C, encoding="utf-8")
            exe = td_path / "test_hk_weather"
            san = sanitizer_flags("-fno-sanitize-recover=all")
            cmd = [
                *cc,
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-DHK_HOST_TEST=1",
                *san,
                f"-I{COMP / 'include'}",
                f"-I{FAKES}",
                f"-I{cj_dir}",
                str(harness),
                str(COMP / "hk_weather_db.c"),
                str(COMP / "hk_weather_config.c"),
                str(COMP / "hk_weather_parse.c"),
                str(COMP / "hk_weather_console.c"),
                str(FAKES / "hk_fake_nvs.c"),
                str(HOST_CJSON),
                "-o",
                str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, f"Compile failed:\n{res.stdout}\n{res.stderr}")
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, f"Test run failed:\n{run.stdout}\n{run.stderr}")
            self.assertIn("ALL HK WEATHER HOST C TESTS PASSED", run.stdout)


if __name__ == "__main__":
    unittest.main()
