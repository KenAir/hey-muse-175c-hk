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

#include "hk_transit_mtr_db.h"

#include <string.h>

static void copy_str(char *dst, size_t cap, const char *src)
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
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* Official DATA.GOV.HK MTR line station sequences (UT = UP order).
 * Branch termini are appended after the main line terminal and handled
 * explicitly in hk_mtr_resolve_direction(). */

static const hk_mtr_station_t s_ktl[] = {
    {"WHA", "黃埔"}, {"HOM", "何文田"}, {"YMT", "油麻地"}, {"MOK", "旺角"},
    {"PRE", "太子"}, {"SKM", "石硤尾"}, {"KOT", "九龍塘"}, {"LOF", "樂富"},
    {"WTS", "黃大仙"}, {"DIH", "鑽石山"}, {"CHH", "彩虹"}, {"KOB", "九龍灣"},
    {"NTK", "牛頭角"}, {"KWT", "觀塘"}, {"LAT", "藍田"}, {"YAT", "油塘"},
    {"TIK", "調景嶺"},
};

static const hk_mtr_station_t s_twl[] = {
    {"CEN", "中環"}, {"ADM", "金鐘"}, {"TST", "尖沙咀"}, {"JOR", "佐敦"},
    {"YMT", "油麻地"}, {"MOK", "旺角"}, {"PRE", "太子"}, {"SSP", "深水埗"},
    {"CSW", "長沙灣"}, {"LCK", "荔枝角"}, {"MEF", "美孚"}, {"LAK", "荔景"},
    {"KWF", "葵芳"}, {"KWH", "葵興"}, {"TWH", "大窩口"}, {"TSW", "荃灣"},
};

static const hk_mtr_station_t s_isl[] = {
    {"KET", "堅尼地城"}, {"HKU", "香港大學"}, {"SYP", "西營盤"}, {"SHW", "上環"},
    {"CEN", "中環"}, {"ADM", "金鐘"}, {"WAC", "灣仔"}, {"CAB", "銅鑼灣"},
    {"TIH", "天后"}, {"FOH", "炮台山"}, {"NOP", "北角"}, {"QUB", "鰂魚涌"},
    {"TAK", "太古"}, {"SWH", "西灣河"}, {"SKW", "筲箕灣"}, {"HFC", "杏花邨"},
    {"CHW", "柴灣"},
};

/* TKL: main branch NOP(0)..TKO(4)..HAH(5)..POA(6); LOHAS branch TKO(4)->LHP(7). */
static const hk_mtr_station_t s_tkl[] = {
    {"NOP", "北角"}, {"QUB", "鰂魚涌"}, {"YAT", "油塘"}, {"TIK", "調景嶺"},
    {"TKO", "將軍澳"}, {"HAH", "坑口"}, {"POA", "寶琳"}, {"LHP", "康城"},
};

/* EAL: main trunk ADM(0)..SHS(12); branches SHS->LOW(13) and SHS->LMC(14). */
static const hk_mtr_station_t s_eal[] = {
    {"ADM", "金鐘"}, {"EXC", "會展"}, {"HUH", "紅磡"}, {"MKK", "旺角東"},
    {"KOT", "九龍塘"}, {"TAW", "大圍"}, {"SHT", "沙田"}, {"FOT", "火炭"},
    {"UNI", "大學"}, {"TAP", "大埔墟"}, {"TWO", "太和"}, {"FAN", "粉嶺"},
    {"SHS", "上水"}, {"LOW", "羅湖"}, {"LMC", "落馬洲"},
};

static const hk_mtr_station_t s_tml[] = {
    {"WKS", "烏溪沙"}, {"MOS", "馬鞍山"}, {"HEO", "恆安"}, {"TSH", "大水坑"},
    {"SHM", "石門"}, {"CIO", "第一城"}, {"STW", "沙田圍"}, {"CKT", "車公廟"},
    {"TAW", "大圍"}, {"HIK", "顯徑"}, {"DIH", "鑽石山"}, {"KAT", "啟德"},
    {"SUW", "宋皇臺"}, {"TKW", "土瓜灣"}, {"HOM", "何文田"}, {"HUH", "紅磡"},
    {"ETS", "尖東"}, {"AUS", "柯士甸"}, {"NAC", "南昌"}, {"MEF", "美孚"},
    {"TWW", "荃灣西"}, {"KSR", "錦上路"}, {"YUL", "元朗"}, {"LOP", "朗屏"},
    {"TIS", "天水圍"}, {"SIH", "兆康"}, {"TUM", "屯門"},
};

static const hk_mtr_station_t s_tcl[] = {
    {"HOK", "香港"}, {"KOW", "九龍"}, {"OLY", "奧運"}, {"NAC", "南昌"},
    {"LAK", "荔景"}, {"TSY", "青衣"}, {"SUN", "欣澳"}, {"TUC", "東涌"},
};

static const hk_mtr_station_t s_sil[] = {
    {"ADM", "金鐘"}, {"OCP", "海洋公園"}, {"WCH", "黃竹坑"}, {"LET", "利東"},
    {"SOH", "海怡半島"},
};

static const hk_mtr_station_t s_ael[] = {
    {"HOK", "香港"}, {"KOW", "九龍"}, {"TSY", "青衣"}, {"AIR", "機場"},
    {"AWE", "博覽館"},
};

/* DRL official UT = DIS -> SUN, DT = SUN -> DIS. */
static const hk_mtr_station_t s_drl[] = {
    {"DIS", "迪士尼"}, {"SUN", "欣澳"},
};

#define ARR_LEN(a) (sizeof(a) / sizeof((a)[0]))

static const hk_mtr_line_t s_lines[] = {
    {"KTL", "觀塘綫",   0x00A651, s_ktl, ARR_LEN(s_ktl)},
    {"TWL", "荃灣綫",   0xE2231A, s_twl, ARR_LEN(s_twl)},
    {"ISL", "港島綫",   0x007DC5, s_isl, ARR_LEN(s_isl)},
    {"TKL", "將軍澳綫", 0x7D499D, s_tkl, ARR_LEN(s_tkl)},
    {"EAL", "東鐵綫",   0x53B7E8, s_eal, ARR_LEN(s_eal)},
    {"TML", "屯馬綫",   0x9A3B26, s_tml, ARR_LEN(s_tml)},
    {"TCL", "東涌綫",   0xF7943E, s_tcl, ARR_LEN(s_tcl)},
    {"SIL", "南港島綫", 0xCBD300, s_sil, ARR_LEN(s_sil)},
    {"AEL", "機場快綫", 0x00888A, s_ael, ARR_LEN(s_ael)},
    {"DRL", "迪士尼綫", 0xF173AC, s_drl, ARR_LEN(s_drl)},
};

size_t hk_mtr_line_count(void)
{
    return ARR_LEN(s_lines);
}

const hk_mtr_line_t *hk_mtr_line_at(size_t idx)
{
    if (idx >= ARR_LEN(s_lines)) {
        return NULL;
    }
    return &s_lines[idx];
}

const hk_mtr_line_t *hk_mtr_find_line(const char *line_code)
{
    if (!line_code || !line_code[0]) {
        return NULL;
    }
    for (size_t i = 0; i < ARR_LEN(s_lines); i++) {
        if (strcmp(s_lines[i].code, line_code) == 0) {
            return &s_lines[i];
        }
    }
    return NULL;
}

const char *hk_mtr_station_name(const char *sta_code)
{
    if (!sta_code || !sta_code[0]) {
        return NULL;
    }
    if (strcmp(sta_code, "RAC") == 0) {
        return "馬場";
    }
    for (size_t i = 0; i < ARR_LEN(s_lines); i++) {
        const hk_mtr_line_t *ln = &s_lines[i];
        for (size_t j = 0; j < ln->station_count; j++) {
            if (strcmp(ln->stations[j].code, sta_code) == 0) {
                return ln->stations[j].name_tc;
            }
        }
    }
    return NULL;
}

static int find_sta_idx(const hk_mtr_line_t *ln, const char *code)
{
    if (!ln || !code) {
        return -1;
    }
    for (size_t i = 0; i < ln->station_count; i++) {
        if (strcmp(ln->stations[i].code, code) == 0) {
            return (int)i;
        }
    }
    return -1;
}

bool hk_mtr_resolve_direction(const char *line_code,
                              const char *orig_code,
                              const char *dest_code,
                              char *dir_out, size_t dir_cap,
                              char *branch_dest_out, size_t branch_cap,
                              char *dest_name_out, size_t dest_name_cap)
{
    const hk_mtr_line_t *ln = hk_mtr_find_line(line_code);
    if (!ln || !orig_code || !dest_code) {
        return false;
    }
    int oi = find_sta_idx(ln, orig_code);
    int di = find_sta_idx(ln, dest_code);
    if (oi < 0 || di < 0 || oi == di) {
        return false;
    }

    const char *dir = "UP";
    const char *branch = "";
    const char *disp_name = ln->stations[di].name_tc;

    if (strcmp(ln->code, "TKL") == 0) {
        /* Junction at TKO (4); HAH=5, POA=6 on Po Lam branch; LHP=7 on LOHAS branch. */
        if (oi == 7) {
            dir = "DOWN";
        } else if (di == 7) {
            if (oi <= 4) {
                dir = "UP";
                branch = "LHP";
            } else {
                /* From HAH/POA to LHP requires going DOWN to TKO first. */
                dir = "DOWN";
            }
        } else if (di > oi) {
            dir = "UP";
            if (oi <= 4 && di >= 5) {
                branch = "POA";
            }
        } else {
            dir = "DOWN";
        }
    } else if (strcmp(ln->code, "EAL") == 0) {
        /* Junction at SHS (12); LOW=13, LMC=14. */
        if (oi == 13 || oi == 14) {
            dir = "DOWN";
        } else if (di == 13) {
            dir = "UP";
            branch = "LOW";
        } else if (di == 14) {
            dir = "UP";
            branch = "LMC";
        } else {
            dir = (di > oi) ? "UP" : "DOWN";
        }
    } else {
        dir = (di > oi) ? "UP" : "DOWN";
    }

    copy_str(dir_out, dir_cap, dir);
    copy_str(branch_dest_out, branch_cap, branch);
    copy_str(dest_name_out, dest_name_cap, disp_name);
    return true;
}

bool hk_mtr_flip_direction(const char *line_code,
                           const char *orig_code,
                           const char *cur_dir,
                           char *new_dir_out, size_t new_dir_cap,
                           char *new_dest_name_out, size_t new_dest_cap)
{
    const hk_mtr_line_t *ln = hk_mtr_find_line(line_code);
    if (!ln || !cur_dir || ln->station_count < 2) {
        return false;
    }
    int oi = orig_code ? find_sta_idx(ln, orig_code) : -1;
    bool going_up = (strcmp(cur_dir, "UP") != 0);

    /* Keep terminal stations pointing away from their end-of-line. */
    if (oi == 0) {
        going_up = true;
    } else if (strcmp(ln->code, "TKL") == 0 && (oi == 6 || oi == 7)) {
        going_up = false;
    } else if (strcmp(ln->code, "EAL") == 0 && (oi == 13 || oi == 14)) {
        going_up = false;
    } else if (oi == (int)ln->station_count - 1) {
        going_up = false;
    }

    copy_str(new_dir_out, new_dir_cap, going_up ? "UP" : "DOWN");

    const char *term_name = NULL;
    if (!going_up) {
        term_name = ln->stations[0].name_tc;
    } else if (strcmp(ln->code, "TKL") == 0) {
        term_name = "寶琳／康城";
    } else if (strcmp(ln->code, "EAL") == 0) {
        term_name = "羅湖／落馬洲";
    } else {
        term_name = ln->stations[ln->station_count - 1].name_tc;
    }
    copy_str(new_dest_name_out, new_dest_cap, term_name);
    return true;
}
