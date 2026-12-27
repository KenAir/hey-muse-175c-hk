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

#include "hk_transit_parse.h"
#include "hk_transit_mtr_db.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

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
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool append_utf8(char *dst, size_t cap, size_t *pos, const char *src)
{
    if (!dst || !pos || !src || cap == 0) {
        return false;
    }
    size_t slen = strlen(src);
    if (*pos + slen >= cap) {
        return false;
    }
    memcpy(dst + *pos, src, slen);
    *pos += slen;
    dst[*pos] = '\0';
    return true;
}

static bool parse_2digits(const char *p, int *out)
{
    if (!isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1])) {
        return false;
    }
    *out = (p[0] - '0') * 10 + (p[1] - '0');
    return true;
}

static bool parse_4digits(const char *p, int *out)
{
    int hi = 0, lo = 0;
    if (!parse_2digits(p, &hi) || !parse_2digits(p + 2, &lo)) {
        return false;
    }
    *out = hi * 100 + lo;
    return true;
}

/* Howard Hinnant civil-to-days since 1970-01-01 (pure integer, zero TZ state). */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

bool hk_transit_parse_iso8601_utc(const char *iso, int64_t *epoch_out)
{
    if (!iso || !epoch_out || strlen(iso) < 19) {
        return false;
    }
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (!parse_4digits(iso, &year) || iso[4] != '-' ||
        !parse_2digits(iso + 5, &mon) || iso[7] != '-' ||
        !parse_2digits(iso + 8, &day) || (iso[10] != 'T' && iso[10] != ' ') ||
        !parse_2digits(iso + 11, &hour) || iso[13] != ':' ||
        !parse_2digits(iso + 14, &min) || iso[16] != ':' ||
        !parse_2digits(iso + 17, &sec)) {
        return false;
    }
    if (mon < 1 || mon > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
        return false;
    }

    const char *tz = iso + 19;
    if (*tz == '.') {
        tz++;
        while (isdigit((unsigned char)*tz)) {
            tz++;
        }
    }

    int64_t tz_offset_sec = 0;
    if (*tz == 'Z' || *tz == 'z' || *tz == '\0') {
        tz_offset_sec = 0;
    } else if (*tz == '+' || *tz == '-') {
        int sign = (*tz == '+') ? 1 : -1;
        tz++;
        int tzh = 0, tzm = 0;
        if (strlen(tz) < 5 || !parse_2digits(tz, &tzh) || tz[2] != ':' || !parse_2digits(tz + 3, &tzm)) {
            return false;
        }
        if (tzh > 14 || tzm > 59) {
            return false;
        }
        tz_offset_sec = (int64_t)sign * ((int64_t)tzh * 3600 + (int64_t)tzm * 60);
    } else {
        return false;
    }

    int64_t days = days_from_civil(year, (unsigned)mon, (unsigned)day);
    int64_t local_sec = days * 86400 + (int64_t)hour * 3600 + (int64_t)min * 60 + (int64_t)sec;
    *epoch_out = local_sec - tz_offset_sec;
    return true;
}

static bool parse_bus_eta_common(const char *json,
                                 const hk_transit_slot_t *slot,
                                 hk_transit_eta_t *out)
{
    if (!json || !slot || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        out->status = HK_ETA_ERROR;
        copy_utf8(out->remark, sizeof(out->remark), "資料解析失敗");
        return false;
    }

    int64_t root_ts = 0;
    bool has_root_ts = false;
    const cJSON *gen = cJSON_GetObjectItemCaseSensitive(root, "generated_timestamp");
    if (cJSON_IsString(gen) && gen->valuestring) {
        has_root_ts = hk_transit_parse_iso8601_utc(gen->valuestring, &root_ts);
    }

    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsArray(data)) {
        cJSON_Delete(root);
        out->status = HK_ETA_ERROR;
        copy_utf8(out->remark, sizeof(out->remark), "回應格式錯誤");
        return false;
    }

    int16_t mins[HK_TRANSIT_MAX_ETAS];
    uint8_t cnt = 0;
    char first_rmk[HK_TRANSIT_REMARK_MAX] = {0};
    char live_dest[HK_TRANSIT_NAME_MAX] = {0};

    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, data) {
        if (!cJSON_IsObject(item)) {
            continue;
        }
        const cJSON *dir_j = cJSON_GetObjectItemCaseSensitive(item, "dir");
        if (slot->dir[0] && cJSON_IsString(dir_j) && dir_j->valuestring) {
            if (strcmp(dir_j->valuestring, slot->dir) != 0) {
                continue;
            }
        }
        const cJSON *dest_j = cJSON_GetObjectItemCaseSensitive(item, "dest_tc");
        if (!live_dest[0] && cJSON_IsString(dest_j) && dest_j->valuestring && dest_j->valuestring[0]) {
            copy_utf8(live_dest, sizeof(live_dest), dest_j->valuestring);
        }
        const cJSON *rmk_j = cJSON_GetObjectItemCaseSensitive(item, "rmk_tc");
        if (!first_rmk[0] && cJSON_IsString(rmk_j) && rmk_j->valuestring && rmk_j->valuestring[0]) {
            copy_utf8(first_rmk, sizeof(first_rmk), rmk_j->valuestring);
        }
        const cJSON *eta_j = cJSON_GetObjectItemCaseSensitive(item, "eta");
        if (!cJSON_IsString(eta_j) || !eta_j->valuestring || !eta_j->valuestring[0]) {
            continue;
        }
        int64_t eta_ep = 0;
        if (!hk_transit_parse_iso8601_utc(eta_j->valuestring, &eta_ep)) {
            continue;
        }
        int64_t now_ep = root_ts;
        bool has_now = has_root_ts;
        const cJSON *ts_j = cJSON_GetObjectItemCaseSensitive(item, "data_timestamp");
        if (cJSON_IsString(ts_j) && ts_j->valuestring) {
            int64_t item_ts = 0;
            if (hk_transit_parse_iso8601_utc(ts_j->valuestring, &item_ts)) {
                now_ep = item_ts;
                has_now = true;
            }
        }
        if (!has_now) {
            continue;
        }
        int64_t diff = eta_ep - now_ep;
        int16_t m = 0;
        if (diff <= 60) {
            m = 0;
        } else {
            int64_t rounded = (diff + 30) / 60;
            if (rounded > 999) {
                rounded = 999;
            }
            m = (int16_t)rounded;
        }
        if (cnt < HK_TRANSIT_MAX_ETAS) {
            mins[cnt++] = m;
        }
    }

    /* Sort ascending just in case API returned out-of-order entries. */
    for (uint8_t i = 0; i < cnt; i++) {
        for (uint8_t j = i + 1; j < cnt; j++) {
            if (mins[j] < mins[i]) {
                int16_t tmp = mins[i];
                mins[i] = mins[j];
                mins[j] = tmp;
            }
        }
    }

    out->count = cnt;
    for (uint8_t i = 0; i < cnt; i++) {
        out->eta_min[i] = mins[i];
    }
    copy_utf8(out->dest_live, sizeof(out->dest_live), live_dest);
    copy_utf8(out->remark, sizeof(out->remark), first_rmk);
    out->status = (cnt > 0) ? HK_ETA_OK : HK_ETA_NO_SERVICE;
    if (cnt == 0 && !out->remark[0]) {
        copy_utf8(out->remark, sizeof(out->remark), "暫無班次");
    }

    cJSON_Delete(root);
    return true;
}

bool hk_transit_parse_kmb_eta(const char *json, const hk_transit_slot_t *slot, hk_transit_eta_t *out)
{
    return parse_bus_eta_common(json, slot, out);
}

bool hk_transit_parse_ctb_eta(const char *json, const hk_transit_slot_t *slot, hk_transit_eta_t *out)
{
    return parse_bus_eta_common(json, slot, out);
}

bool hk_transit_parse_mtr_eta(const char *json, const hk_transit_slot_t *slot, hk_transit_eta_t *out)
{
    if (!json || !slot || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        out->status = HK_ETA_ERROR;
        copy_utf8(out->remark, sizeof(out->remark), "港鐵資料解析失敗");
        return false;
    }

    const cJSON *st = cJSON_GetObjectItemCaseSensitive(root, "status");
    if (cJSON_IsNumber(st) && st->valueint == 0) {
        const cJSON *msg = cJSON_GetObjectItemCaseSensitive(root, "message");
        out->status = HK_ETA_NO_SERVICE;
        copy_utf8(out->remark, sizeof(out->remark),
                  (cJSON_IsString(msg) && msg->valuestring && msg->valuestring[0])
                      ? msg->valuestring
                      : "服務調整中");
        cJSON_Delete(root);
        return true;
    }

    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsObject(data)) {
        cJSON_Delete(root);
        out->status = HK_ETA_ERROR;
        copy_utf8(out->remark, sizeof(out->remark), "港鐵回應異常");
        return false;
    }

    char key[32];
    snprintf(key, sizeof(key), "%s-%s", slot->route, slot->stop_id);
    const cJSON *entry = cJSON_GetObjectItemCaseSensitive(data, key);
    if (!cJSON_IsObject(entry)) {
        cJSON_Delete(root);
        out->status = HK_ETA_NO_SERVICE;
        copy_utf8(out->remark, sizeof(out->remark), "暫無列車資料");
        return true;
    }

    const char *dir_key = (strcmp(slot->dir, "DOWN") == 0) ? "DOWN" : "UP";
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(entry, dir_key);
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        out->status = HK_ETA_NO_SERVICE;
        copy_utf8(out->remark, sizeof(out->remark), "暫無班次");
        return true;
    }

    uint8_t cnt = 0;
    const cJSON *tr = NULL;
    cJSON_ArrayForEach(tr, arr) {
        if (!cJSON_IsObject(tr)) {
            continue;
        }
        const cJSON *dest_j = cJSON_GetObjectItemCaseSensitive(tr, "dest");
        if (slot->dest_code[0] && cJSON_IsString(dest_j) && dest_j->valuestring) {
            if (strcmp(dest_j->valuestring, slot->dest_code) != 0) {
                continue;
            }
        }
        const cJSON *ttnt_j = cJSON_GetObjectItemCaseSensitive(tr, "ttnt");
        int m = -1;
        if (cJSON_IsString(ttnt_j) && ttnt_j->valuestring && ttnt_j->valuestring[0]) {
            char *endp = NULL;
            long v = strtol(ttnt_j->valuestring, &endp, 10);
            if (endp && *endp == '\0' && v >= 0 && v <= 999) {
                m = (int)v;
            }
        } else if (cJSON_IsNumber(ttnt_j) && ttnt_j->valueint >= 0) {
            m = ttnt_j->valueint;
        }
        if (m < 0) {
            continue;
        }
        if (cnt == 0) {
            const cJSON *plat_j = cJSON_GetObjectItemCaseSensitive(tr, "plat");
            if (cJSON_IsString(plat_j) && plat_j->valuestring) {
                copy_utf8(out->plat, sizeof(out->plat), plat_j->valuestring);
            }
            if (cJSON_IsString(dest_j) && dest_j->valuestring) {
                const char *dn = hk_mtr_station_name(dest_j->valuestring);
                copy_utf8(out->dest_live, sizeof(out->dest_live), dn ? dn : dest_j->valuestring);
            }
        }
        if (cnt < HK_TRANSIT_MAX_ETAS) {
            out->eta_min[cnt++] = (int16_t)m;
        }
    }

    out->count = cnt;
    out->status = (cnt > 0) ? HK_ETA_OK : HK_ETA_NO_SERVICE;
    if (cnt == 0) {
        copy_utf8(out->remark, sizeof(out->remark), "暫無班次");
    }
    cJSON_Delete(root);
    return true;
}

bool hk_transit_parse_kmb_route_dir(const char *json, hk_transit_dir_info_t *out)
{
    if (!json || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        return false;
    }
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsObject(data)) {
        cJSON_Delete(root);
        return false;
    }
    const cJSON *bound = cJSON_GetObjectItemCaseSensitive(data, "bound");
    const cJSON *svc = cJSON_GetObjectItemCaseSensitive(data, "service_type");
    const cJSON *orig = cJSON_GetObjectItemCaseSensitive(data, "orig_tc");
    const cJSON *dest = cJSON_GetObjectItemCaseSensitive(data, "dest_tc");
    if (!cJSON_IsString(bound) || !bound->valuestring || !bound->valuestring[0] ||
        !cJSON_IsString(dest) || !dest->valuestring || !dest->valuestring[0]) {
        cJSON_Delete(root);
        return false;
    }
    out->valid = true;
    copy_utf8(out->dir, sizeof(out->dir), bound->valuestring);
    copy_utf8(out->service_type, sizeof(out->service_type),
              (cJSON_IsString(svc) && svc->valuestring && svc->valuestring[0]) ? svc->valuestring : "1");
    copy_utf8(out->orig_tc, sizeof(out->orig_tc),
              (cJSON_IsString(orig) && orig->valuestring) ? orig->valuestring : "");
    copy_utf8(out->dest_tc, sizeof(out->dest_tc), dest->valuestring);
    cJSON_Delete(root);
    return true;
}

bool hk_transit_parse_ctb_route_info(const char *json, hk_transit_dir_info_t *out_o, hk_transit_dir_info_t *out_i)
{
    if (!json || !out_o || !out_i) {
        return false;
    }
    memset(out_o, 0, sizeof(*out_o));
    memset(out_i, 0, sizeof(*out_i));
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        return false;
    }
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsObject(data)) {
        cJSON_Delete(root);
        return false;
    }
    const cJSON *orig = cJSON_GetObjectItemCaseSensitive(data, "orig_tc");
    const cJSON *dest = cJSON_GetObjectItemCaseSensitive(data, "dest_tc");
    if (!cJSON_IsString(orig) || !orig->valuestring || !orig->valuestring[0] ||
        !cJSON_IsString(dest) || !dest->valuestring || !dest->valuestring[0]) {
        cJSON_Delete(root);
        return false;
    }
    out_o->valid = true;
    copy_utf8(out_o->dir, sizeof(out_o->dir), "O");
    copy_utf8(out_o->orig_tc, sizeof(out_o->orig_tc), orig->valuestring);
    copy_utf8(out_o->dest_tc, sizeof(out_o->dest_tc), dest->valuestring);

    out_i->valid = true;
    copy_utf8(out_i->dir, sizeof(out_i->dir), "I");
    copy_utf8(out_i->orig_tc, sizeof(out_i->orig_tc), dest->valuestring);
    copy_utf8(out_i->dest_tc, sizeof(out_i->dest_tc), orig->valuestring);

    cJSON_Delete(root);
    return true;
}

size_t hk_transit_parse_route_stops(const char *json,
                                    char (*stop_ids_out)[HK_TRANSIT_STOP_ID_MAX],
                                    size_t max_stops)
{
    if (!json || !stop_ids_out || max_stops == 0) {
        return 0;
    }
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        return 0;
    }
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsArray(data)) {
        cJSON_Delete(root);
        return 0;
    }
    size_t n = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, data) {
        if (n >= max_stops) {
            break;
        }
        const cJSON *sid = cJSON_GetObjectItemCaseSensitive(item, "stop");
        if (cJSON_IsString(sid) && sid->valuestring && sid->valuestring[0]) {
            copy_utf8(stop_ids_out[n], HK_TRANSIT_STOP_ID_MAX, sid->valuestring);
            n++;
        }
    }
    cJSON_Delete(root);
    return n;
}

bool hk_transit_parse_stop_name(const char *json, char *name_out, size_t cap)
{
    if (!json || !name_out || cap == 0) {
        return false;
    }
    name_out[0] = '\0';
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        return false;
    }
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const cJSON *name = cJSON_IsObject(data) ? cJSON_GetObjectItemCaseSensitive(data, "name_tc") : NULL;
    bool ok = false;
    if (cJSON_IsString(name) && name->valuestring && name->valuestring[0]) {
        copy_utf8(name_out, cap, name->valuestring);
        ok = true;
    }
    cJSON_Delete(root);
    return ok;
}

static void format_one_slot_speech(const hk_transit_slot_t *s,
                                   const hk_transit_eta_t *e,
                                   char *buf, size_t cap)
{
    buf[0] = '\0';
    size_t pos = 0;
    const char *dest = (e && e->dest_live[0]) ? e->dest_live : s->dest_name;

    if (s->op == HK_OP_MTR) {
        const hk_mtr_line_t *ln = hk_mtr_find_line(s->route);
        append_utf8(buf, cap, &pos, "港鐵");
        append_utf8(buf, cap, &pos, ln ? ln->name_tc : s->route);
        if (s->stop_name[0]) {
            append_utf8(buf, cap, &pos, s->stop_name);
            append_utf8(buf, cap, &pos, "站");
        }
    } else if (s->op == HK_OP_KMB) {
        append_utf8(buf, cap, &pos, "九巴");
        append_utf8(buf, cap, &pos, s->route);
    } else if (s->op == HK_OP_CTB) {
        append_utf8(buf, cap, &pos, "城巴");
        append_utf8(buf, cap, &pos, s->route);
    }

    if (dest && dest[0]) {
        append_utf8(buf, cap, &pos, "往");
        append_utf8(buf, cap, &pos, dest);
    }
    append_utf8(buf, cap, &pos, "，");

    if (!e || e->status == HK_ETA_ERROR) {
        append_utf8(buf, cap, &pos, "暫時查唔到班次。");
        return;
    }
    if (e->status != HK_ETA_OK || e->count == 0) {
        append_utf8(buf, cap, &pos, "暫時未有班次。");
        return;
    }

    char num[48];
    if (e->eta_min[0] <= 0) {
        append_utf8(buf, cap, &pos, "即將到達");
    } else {
        snprintf(num, sizeof(num), "仲有%d分鐘到", (int)e->eta_min[0]);
        append_utf8(buf, cap, &pos, num);
    }
    if (e->count >= 2) {
        snprintf(num, sizeof(num), "，下一班%d分鐘", (int)e->eta_min[1]);
        append_utf8(buf, cap, &pos, num);
    }
    append_utf8(buf, cap, &pos, "。");
}

size_t hk_transit_format_speech(const hk_transit_slot_t slots[HK_TRANSIT_SLOTS_PER_PROF],
                                const hk_transit_eta_t etas[HK_TRANSIT_SLOTS_PER_PROF],
                                int single_slot_in_prof,
                                char *out, size_t cap)
{
    if (!slots || !etas || !out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    size_t pos = 0;

    int start = 0;
    int end = HK_TRANSIT_SLOTS_PER_PROF;
    if (single_slot_in_prof >= 0 && single_slot_in_prof < HK_TRANSIT_SLOTS_PER_PROF) {
        start = single_slot_in_prof;
        end = single_slot_in_prof + 1;
    }

    int spoken = 0;
    for (int i = start; i < end; i++) {
        if (slots[i].op == HK_OP_EMPTY) {
            continue;
        }
        char part[160];
        format_one_slot_speech(&slots[i], &etas[i], part, sizeof(part));
        if (!append_utf8(out, cap, &pos, part)) {
            break;
        }
        spoken++;
    }

    if (spoken == 0) {
        copy_utf8(out, cap, "呢組未有收藏路線，可以喺設定或電腦加入常用路線。");
        pos = strlen(out);
    }
    return pos;
}

static bool contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            /* For short ASCII bus routes like "1A", avoid partial digit match inside "11A". */
            bool prev_alnum = (p > hay) && isalnum((unsigned char)p[-1]);
            bool next_alnum = p[nlen] && isalnum((unsigned char)p[nlen]);
            if (((unsigned char)needle[0] < 0x80) && (prev_alnum || next_alnum)) {
                continue;
            }
            return true;
        }
    }
    return false;
}

/* Normalize common Cantonese spoken digits ("一A" -> "1A") into a scratch buffer. */
static void normalize_spoken_digits(const char *src, char *out, size_t cap)
{
    static const struct { const char *zh; char d; } map[] = {
        {"零", '0'}, {"〇", '0'}, {"一", '1'}, {"二", '2'}, {"兩", '2'},
        {"三", '3'}, {"四", '4'}, {"五", '5'}, {"六", '6'}, {"七", '7'},
        {"八", '8'}, {"九", '9'},
    };
    size_t pos = 0;
    const char *p = src;
    while (*p && pos + 1 < cap) {
        bool replaced = false;
        for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
            size_t mlen = strlen(map[i].zh);
            if (strncmp(p, map[i].zh, mlen) == 0) {
                out[pos++] = map[i].d;
                p += mlen;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            out[pos++] = *p++;
        }
    }
    out[pos] = '\0';
}

void hk_transit_match_voice_query(const char *heard_utf8,
                                  const hk_transit_cfg_t *cfg,
                                  hk_voice_query_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->slot_idx = -1;
    if (!heard_utf8 || !heard_utf8[0] || !cfg) {
        out->kind = HK_VOICE_Q_NONE;
        return;
    }

    /* 1. Profile switch intents (never confuse "下班車" = next vehicle with "下班" = off work). */
    if (strstr(heard_utf8, "放工") ||
        (strstr(heard_utf8, "下班") && !strstr(heard_utf8, "下班車")) ||
        strstr(heard_utf8, "返屋企") || strstr(heard_utf8, "回家")) {
        out->kind = HK_VOICE_Q_SWITCH_PROFILE;
        out->target_profile = 1;
        return;
    }
    if (strstr(heard_utf8, "返工") || strstr(heard_utf8, "上班") ||
        strstr(heard_utf8, "出門")) {
        out->kind = HK_VOICE_Q_SWITCH_PROFILE;
        out->target_profile = 0;
        return;
    }

    char norm[256];
    normalize_spoken_digits(heard_utf8, norm, sizeof(norm));

    /* 2. Match specific bookmarked route/line/station (active profile first). */
    uint8_t base = (cfg->active_profile < HK_TRANSIT_PROFILES) ? cfg->active_profile : 0;
    for (uint8_t pass = 0; pass < HK_TRANSIT_PROFILES; pass++) {
        uint8_t p = (uint8_t)((base + pass) % HK_TRANSIT_PROFILES);
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            int idx = (int)p * HK_TRANSIT_SLOTS_PER_PROF + i;
            const hk_transit_slot_t *s = &cfg->slots[idx];
            if (s->op == HK_OP_EMPTY) {
                continue;
            }
            if (s->op == HK_OP_MTR) {
                const hk_mtr_line_t *ln = hk_mtr_find_line(s->route);
                /* Match either line code ("KTL"), full line name ("觀塘綫"), or base name ("觀塘"). */
                if (contains_ci(heard_utf8, s->route) ||
                    (ln && strstr(heard_utf8, ln->name_tc))) {
                    out->kind = HK_VOICE_Q_SPEAK_SLOT;
                    out->slot_idx = (int8_t)idx;
                    return;
                }
                if (ln && strlen(ln->name_tc) > 3) {
                    /* Strip trailing "綫" (3 UTF-8 bytes) for spoken "觀塘線" / "觀塘". */
                    char stem[32];
                    size_t slen = strlen(ln->name_tc);
                    if (slen > 3 && slen < sizeof(stem)) {
                        memcpy(stem, ln->name_tc, slen - 3);
                        stem[slen - 3] = '\0';
                        if (strstr(heard_utf8, stem)) {
                            out->kind = HK_VOICE_Q_SPEAK_SLOT;
                            out->slot_idx = (int8_t)idx;
                            return;
                        }
                    }
                }
            } else {
                if (contains_ci(heard_utf8, s->route) || contains_ci(norm, s->route)) {
                    out->kind = HK_VOICE_Q_SPEAK_SLOT;
                    out->slot_idx = (int8_t)idx;
                    return;
                }
            }
        }
    }

    /* 3. Operator-specific or general arrival readout (Screen 4 dictation button). */
    if (strstr(heard_utf8, "港鐵") || strstr(heard_utf8, "地鐵") || strstr(heard_utf8, "MTR") || strstr(heard_utf8, "mtr")) {
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            int idx = (int)base * HK_TRANSIT_SLOTS_PER_PROF + i;
            if (cfg->slots[idx].op == HK_OP_MTR) {
                out->kind = HK_VOICE_Q_SPEAK_SLOT;
                out->slot_idx = (int8_t)idx;
                return;
            }
        }
    }

    out->kind = HK_VOICE_Q_SPEAK_ALL;
}
