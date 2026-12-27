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

#include "hk_transit.h"
#include "hk_transit_config.h"
#include "hk_transit_mtr_db.h"
#include "hk_transit_net.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "muse_lang.h"
#include "muse_voice.h"
#include "muse_wifi.h"

static const char *TAG = "hk_transit_ui";

#define AUTO_REFRESH_MS 45000
#define UI_POLL_MS      250

#define COL_BG          0x000000
#define COL_CARD        0x161B22
#define COL_CARD_BORDER 0x2B333E
#define COL_BTN         0x1F2733
#define COL_ACCENT      0x2F81F7
#define COL_TEXT        0xF0F6FC
#define COL_DIM         0x8B949E
#define COL_ETA_NOW     0x3FB950
#define COL_ETA_SOON    0xF0B429
#define COL_KMB         0xD9232E
#define COL_CTB         0xD98A1C
#define COL_MTR_DEF     0x00A699
#define COL_VOICE_REC   0xDA3633

typedef enum {
    ED_CLOSED = 0,
    ED_PICK_SLOT,
    ED_PICK_OP,
    ED_MTR_LINE,
    ED_MTR_ORIG,
    ED_MTR_DEST,
    ED_BUS_KEYPAD,
    ED_BUS_DIR,
    ED_BUS_STOP,
} editor_step_t;

static lv_obj_t *s_tile;
static lv_obj_t *s_main_box;
static lv_obj_t *s_prof_btn;
static lv_obj_t *s_prof_lbl;
static lv_obj_t *s_status_lbl;

typedef struct {
    lv_obj_t *card;
    lv_obj_t *badge;
    lv_obj_t *badge_lbl;
    lv_obj_t *title_lbl;
    lv_obj_t *eta_lbl;
    lv_obj_t *flip_btn;
} card_ui_t;

static card_ui_t s_cards[HK_TRANSIT_SLOTS_PER_PROF];

/* Voice query overlay */
static lv_obj_t *s_voice_overlay;
static lv_obj_t *s_voice_status_lbl;
static lv_obj_t *s_voice_heard_lbl;
static atomic_bool s_voice_active = false;
static atomic_bool s_voice_done_flag = false;
static bool s_voice_done_ok = false;
static char s_voice_done_text[160];

/* On-device editor overlay */
static lv_obj_t *s_ed_overlay;
static lv_obj_t *s_ed_title_lbl;
static lv_obj_t *s_ed_body;
static editor_step_t s_ed_step = ED_CLOSED;
static uint8_t s_ed_slot_idx = 0; /* 0..7 global */
static hk_transit_op_t s_ed_op = HK_OP_KMB;
static size_t s_ed_mtr_line = 0;
static char s_ed_mtr_orig[8];
static char s_ed_bus_route[HK_TRANSIT_ROUTE_MAX];
static bool s_ed_bus_alpha_mode = false;
static hk_transit_dir_info_t s_ed_bus_dir;
static uint16_t s_ed_bus_page = 0;
static lv_obj_t *s_ed_keypad_preview;
static bool s_ed_waiting_dirs = false;
static bool s_ed_waiting_stops = false;

static atomic_bool s_visible = false;
static atomic_bool s_dirty = false;
static int64_t s_last_auto_ms = 0;

static const lv_font_t *ui_font16(void)
{
    return muse_lang_montserrat(&lv_font_montserrat_16);
}

static const lv_font_t *ui_font20(void)
{
    return muse_lang_montserrat(&lv_font_montserrat_20);
}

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

static lv_obj_t *make_pill_btn(lv_obj_t *parent,
                               int32_t w,
                               int32_t h,
                               uint32_t bg_hex,
                               const char *text,
                               const lv_font_t *font,
                               lv_event_cb_t cb,
                               void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, h / 2, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_pad_all(btn, 4, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
    }
    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, font ? font : ui_font16(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_center(lbl);
    return btn;
}

static void render_main_cards(void);
static void render_editor_step(void);

static void close_editor(void)
{
    s_ed_step = ED_CLOSED;
    s_ed_waiting_dirs = false;
    s_ed_waiting_stops = false;
    if (s_ed_overlay) {
        lv_obj_add_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    render_main_cards();
}

/* ---- Main View Callbacks ---- */

static void on_profile_toggle(lv_event_t *e)
{
    (void)e;
    uint8_t cur = hk_transit_config_get_profile();
    (void)hk_transit_config_set_profile(cur == 0 ? 1 : 0);
    render_main_cards();
    hk_transit_net_request_refresh();
}

static void on_card_clicked(lv_event_t *e)
{
    int local_i = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t prof = hk_transit_config_get_profile();
    int global_i = (int)prof * HK_TRANSIT_SLOTS_PER_PROF + local_i;
    hk_transit_slot_t s;
    if (hk_transit_config_get_slot((uint8_t)global_i, &s) && s.op != HK_OP_EMPTY) {
        hk_transit_net_request_speak(global_i);
    }
}

static void on_mtr_flip_clicked(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    int local_i = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t prof = hk_transit_config_get_profile();
    uint8_t global_i = (uint8_t)(prof * HK_TRANSIT_SLOTS_PER_PROF + local_i);
    hk_transit_slot_t s;
    if (!hk_transit_config_get_slot(global_i, &s) || s.op != HK_OP_MTR) {
        return;
    }
    char new_dir[HK_TRANSIT_DIR_MAX];
    char new_dest[HK_TRANSIT_NAME_MAX];
    if (hk_mtr_flip_direction(s.route, s.stop_id, s.dir,
                              new_dir, sizeof(new_dir),
                              new_dest, sizeof(new_dest))) {
        copy_str(s.dir, sizeof(s.dir), new_dir);
        s.dest_code[0] = '\0';
        copy_str(s.dest_name, sizeof(s.dest_name), new_dest);
        (void)hk_transit_config_set_slot(global_i, &s);
        render_main_cards();
        hk_transit_net_request_refresh();
    }
}

static void on_refresh_clicked(lv_event_t *e)
{
    (void)e;
    hk_transit_net_request_refresh();
}

static void on_speak_all_clicked(lv_event_t *e)
{
    (void)e;
    hk_transit_net_request_speak(-1);
}

/* Voice query dictation callback (invoked from voice_task; marshalled to LVGL). */
static void on_dictation_complete(bool ok, const char *text)
{
    s_voice_done_ok = ok;
    copy_str(s_voice_done_text, sizeof(s_voice_done_text), text ? text : "");
    atomic_store(&s_voice_active, false);
    atomic_store(&s_voice_done_flag, true);
    atomic_store(&s_dirty, true);
}

static void on_voice_btn_clicked(lv_event_t *e)
{
    (void)e;
    if (atomic_load(&s_voice_active)) {
#if CONFIG_MUSE_DICTATION_FIELD
        muse_voice_stop_dictation();
#endif
        return;
    }
#if CONFIG_MUSE_DICTATION_FIELD
    if (!muse_wifi_connected()) {
        if (s_status_lbl) {
            lv_label_set_text(s_status_lbl, "未連 Wi-Fi");
        }
        return;
    }
    atomic_store(&s_voice_done_flag, false);
    if (muse_voice_request_dictation(on_dictation_complete, 4500)) {
        atomic_store(&s_voice_active, true);
        if (s_voice_overlay) {
            lv_label_set_text(s_voice_status_lbl, LV_SYMBOL_AUDIO " 聆聽廣東話中…");
            lv_label_set_text(s_voice_heard_lbl, "例如：「1A仲有幾耐」「報站」「放工組」\n(再按一下立即結束)");
            lv_obj_remove_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_status_lbl) {
        lv_label_set_text(s_status_lbl, "語音忙碌中");
    }
#endif
}

static void on_voice_overlay_tap(lv_event_t *e)
{
    (void)e;
    if (atomic_load(&s_voice_active)) {
#if CONFIG_MUSE_DICTATION_FIELD
        muse_voice_stop_dictation();
#endif
    } else if (s_voice_overlay) {
        lv_obj_add_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_edit_btn_clicked(lv_event_t *e)
{
    (void)e;
    s_ed_step = ED_PICK_SLOT;
    if (s_ed_overlay) {
        lv_obj_remove_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    render_editor_step();
}

/* ---- On-Device Editor Callbacks ---- */

static void on_ed_back(lv_event_t *e)
{
    (void)e;
    s_ed_waiting_dirs = false;
    s_ed_waiting_stops = false;
    switch (s_ed_step) {
    case ED_PICK_SLOT:   close_editor(); return;
    case ED_PICK_OP:     s_ed_step = ED_PICK_SLOT; break;
    case ED_MTR_LINE:
    case ED_BUS_KEYPAD:  s_ed_step = ED_PICK_OP; break;
    case ED_MTR_ORIG:    s_ed_step = ED_MTR_LINE; break;
    case ED_MTR_DEST:    s_ed_step = ED_MTR_ORIG; break;
    case ED_BUS_DIR:     s_ed_step = ED_BUS_KEYPAD; break;
    case ED_BUS_STOP:    s_ed_step = ED_BUS_DIR; break;
    default:             close_editor(); return;
    }
    render_editor_step();
}

static void on_ed_pick_slot(lv_event_t *e)
{
    int local_i = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t prof = hk_transit_config_get_profile();
    s_ed_slot_idx = (uint8_t)(prof * HK_TRANSIT_SLOTS_PER_PROF + local_i);
    s_ed_step = ED_PICK_OP;
    render_editor_step();
}

static void on_ed_pick_op(lv_event_t *e)
{
    hk_transit_op_t op = (hk_transit_op_t)(intptr_t)lv_event_get_user_data(e);
    if (op == HK_OP_EMPTY) {
        hk_transit_slot_t empty_slot;
        memset(&empty_slot, 0, sizeof(empty_slot));
        empty_slot.op = HK_OP_EMPTY;
        (void)hk_transit_config_set_slot(s_ed_slot_idx, &empty_slot);
        close_editor();
        return;
    }
    s_ed_op = op;
    if (op == HK_OP_MTR) {
        s_ed_step = ED_MTR_LINE;
    } else {
        s_ed_bus_route[0] = '\0';
        s_ed_bus_alpha_mode = false;
        s_ed_step = ED_BUS_KEYPAD;
    }
    render_editor_step();
}

static void on_ed_mtr_line(lv_event_t *e)
{
    s_ed_mtr_line = (size_t)(intptr_t)lv_event_get_user_data(e);
    s_ed_step = ED_MTR_ORIG;
    render_editor_step();
}

static void on_ed_mtr_orig(lv_event_t *e)
{
    size_t sta_idx = (size_t)(intptr_t)lv_event_get_user_data(e);
    const hk_mtr_line_t *ln = hk_mtr_line_at(s_ed_mtr_line);
    if (!ln || sta_idx >= ln->station_count) {
        return;
    }
    copy_str(s_ed_mtr_orig, sizeof(s_ed_mtr_orig), ln->stations[sta_idx].code);
    s_ed_step = ED_MTR_DEST;
    render_editor_step();
}

static void on_ed_mtr_dest(lv_event_t *e)
{
    size_t dest_idx = (size_t)(intptr_t)lv_event_get_user_data(e);
    const hk_mtr_line_t *ln = hk_mtr_line_at(s_ed_mtr_line);
    if (!ln || dest_idx >= ln->station_count) {
        return;
    }
    char dir[HK_TRANSIT_DIR_MAX];
    char branch[HK_TRANSIT_DEST_CODE_MAX];
    char dname[HK_TRANSIT_NAME_MAX];
    if (!hk_mtr_resolve_direction(ln->code, s_ed_mtr_orig, ln->stations[dest_idx].code,
                                  dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname))) {
        return;
    }
    hk_transit_slot_t slot;
    memset(&slot, 0, sizeof(slot));
    slot.op = HK_OP_MTR;
    copy_str(slot.route, sizeof(slot.route), ln->code);
    copy_str(slot.dir, sizeof(slot.dir), dir);
    copy_str(slot.stop_id, sizeof(slot.stop_id), s_ed_mtr_orig);
    copy_str(slot.dest_code, sizeof(slot.dest_code), branch);
    const char *oname = hk_mtr_station_name(s_ed_mtr_orig);
    copy_str(slot.stop_name, sizeof(slot.stop_name), oname ? oname : s_ed_mtr_orig);
    copy_str(slot.dest_name, sizeof(slot.dest_name), dname);
    (void)hk_transit_config_set_slot(s_ed_slot_idx, &slot);
    close_editor();
    hk_transit_net_request_refresh();
}

static void on_ed_bus_key(lv_event_t *e)
{
    const char *k = (const char *)lv_event_get_user_data(e);
    if (!k) {
        return;
    }
    if (strcmp(k, "MODE") == 0) {
        s_ed_bus_alpha_mode = !s_ed_bus_alpha_mode;
        render_editor_step();
        return;
    }
    if (strcmp(k, "DEL") == 0) {
        size_t n = strlen(s_ed_bus_route);
        if (n > 0) {
            s_ed_bus_route[n - 1] = '\0';
        }
    } else if (strcmp(k, "OK") == 0) {
        if (s_ed_bus_route[0] != '\0') {
            s_ed_step = ED_BUS_DIR;
            s_ed_waiting_dirs = true;
            hk_transit_net_lookup_bus_dirs(s_ed_op, s_ed_bus_route);
            render_editor_step();
        }
        return;
    } else {
        size_t n = strlen(s_ed_bus_route);
        if (n + 1 < HK_TRANSIT_ROUTE_MAX - 1) {
            s_ed_bus_route[n] = k[0];
            s_ed_bus_route[n + 1] = '\0';
        }
    }
    if (s_ed_keypad_preview) {
        lv_label_set_text(s_ed_keypad_preview, s_ed_bus_route[0] ? s_ed_bus_route : "輸入路線 (如 1A)");
    }
}

static void on_ed_bus_dir_pick(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    hk_transit_lookup_dirs_res_t res = {0};
    hk_transit_net_get_bus_dirs(&res);
    if (!res.ok || idx < 0 || idx >= res.dir_count) {
        return;
    }
    s_ed_bus_dir = res.dirs[idx];
    s_ed_bus_page = 0;
    s_ed_step = ED_BUS_STOP;
    s_ed_waiting_stops = true;
    hk_transit_net_lookup_bus_stops(s_ed_op, s_ed_bus_route,
                                    s_ed_bus_dir.dir, s_ed_bus_dir.service_type, 0);
    render_editor_step();
}

static void on_ed_bus_page(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    hk_transit_lookup_stops_res_t res = {0};
    hk_transit_net_get_bus_stops(&res);
    int next = (int)s_ed_bus_page + delta;
    int max_page = res.total_stops > 0 ? (int)((res.total_stops - 1) / HK_TRANSIT_PAGE_STOPS) : 0;
    if (next < 0) next = 0;
    if (next > max_page) next = max_page;
    s_ed_bus_page = (uint16_t)next;
    s_ed_waiting_stops = true;
    hk_transit_net_lookup_bus_stops(s_ed_op, s_ed_bus_route,
                                    s_ed_bus_dir.dir, s_ed_bus_dir.service_type, s_ed_bus_page);
    render_editor_step();
}

static void on_ed_bus_stop_pick(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    hk_transit_lookup_stops_res_t res = {0};
    hk_transit_net_get_bus_stops(&res);
    if (!res.ok || idx < 0 || idx >= res.count) {
        return;
    }
    hk_transit_slot_t slot;
    memset(&slot, 0, sizeof(slot));
    slot.op = s_ed_op;
    copy_str(slot.route, sizeof(slot.route), s_ed_bus_route);
    copy_str(slot.dir, sizeof(slot.dir), s_ed_bus_dir.dir);
    copy_str(slot.service_type, sizeof(slot.service_type),
             s_ed_bus_dir.service_type[0] ? s_ed_bus_dir.service_type : (s_ed_op == HK_OP_KMB ? "1" : ""));
    copy_str(slot.stop_id, sizeof(slot.stop_id), res.items[idx].stop_id);
    copy_str(slot.stop_name, sizeof(slot.stop_name), res.items[idx].name_tc);
    copy_str(slot.dest_name, sizeof(slot.dest_name), s_ed_bus_dir.dest_tc);
    (void)hk_transit_config_set_slot(s_ed_slot_idx, &slot);
    close_editor();
    hk_transit_net_request_refresh();
}

static void add_list_row_btn(lv_obj_t *parent, const char *text, uint32_t bg_hex,
                             lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 310, 44);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_pad_hor(btn, 12, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_width(lbl, 284);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
    lv_label_set_text(lbl, text);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);
}

static void render_editor_step(void)
{
    if (!s_ed_overlay || !s_ed_body) {
        return;
    }
    lv_obj_clean(s_ed_body);
    s_ed_keypad_preview = NULL;

    lv_obj_set_flex_flow(s_ed_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ed_body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_ed_body, 6, 0);
    lv_obj_scroll_to_y(s_ed_body, 0, LV_ANIM_OFF);

    if (s_ed_step == ED_PICK_SLOT) {
        uint8_t prof = hk_transit_config_get_profile();
        lv_label_set_text(s_ed_title_lbl, prof == 0 ? "編輯：返工組" : "編輯：放工組");
        hk_transit_cfg_t cfg;
        hk_transit_config_get(&cfg);
        int base = (int)prof * HK_TRANSIT_SLOTS_PER_PROF;
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            const hk_transit_slot_t *s = &cfg.slots[base + i];
            char line[128];
            if (s->op == HK_OP_EMPTY) {
                snprintf(line, sizeof(line), "第 %d 格：(空)", i + 1);
            } else {
                const char *opn = (s->op == HK_OP_KMB) ? "九巴" : (s->op == HK_OP_CTB) ? "城巴" : "港鐵";
                snprintf(line, sizeof(line), "第 %d 格：%s %s %s", i + 1, opn, s->route, s->stop_name);
            }
            add_list_row_btn(s_ed_body, line, COL_CARD, on_ed_pick_slot, (void *)(intptr_t)i);
        }
    } else if (s_ed_step == ED_PICK_OP) {
        char hdr[48];
        snprintf(hdr, sizeof(hdr), "第 %d 格：揀營運商", (int)(s_ed_slot_idx % HK_TRANSIT_SLOTS_PER_PROF) + 1);
        lv_label_set_text(s_ed_title_lbl, hdr);
        add_list_row_btn(s_ed_body, "九巴 (KMB) — 輸入路線號", COL_KMB, on_ed_pick_op, (void *)(intptr_t)HK_OP_KMB);
        add_list_row_btn(s_ed_body, "城巴 (CTB) — 輸入路線號", COL_CTB, on_ed_pick_op, (void *)(intptr_t)HK_OP_CTB);
        add_list_row_btn(s_ed_body, "港鐵 (MTR) — 揀起點與終點", COL_MTR_DEF, on_ed_pick_op, (void *)(intptr_t)HK_OP_MTR);
        add_list_row_btn(s_ed_body, LV_SYMBOL_TRASH " 清空呢格", COL_BTN, on_ed_pick_op, (void *)(intptr_t)HK_OP_EMPTY);
    } else if (s_ed_step == ED_MTR_LINE) {
        lv_label_set_text(s_ed_title_lbl, "港鐵：揀路線");
        for (size_t i = 0; i < hk_mtr_line_count(); i++) {
            const hk_mtr_line_t *ln = hk_mtr_line_at(i);
            add_list_row_btn(s_ed_body, ln->name_tc, COL_CARD, on_ed_mtr_line, (void *)(intptr_t)i);
        }
    } else if (s_ed_step == ED_MTR_ORIG) {
        const hk_mtr_line_t *ln = hk_mtr_line_at(s_ed_mtr_line);
        lv_label_set_text(s_ed_title_lbl, "揀起點站 (上車站)");
        if (ln) {
            for (size_t i = 0; i < ln->station_count; i++) {
                add_list_row_btn(s_ed_body, ln->stations[i].name_tc, COL_CARD, on_ed_mtr_orig, (void *)(intptr_t)i);
            }
        }
    } else if (s_ed_step == ED_MTR_DEST) {
        const hk_mtr_line_t *ln = hk_mtr_line_at(s_ed_mtr_line);
        lv_label_set_text(s_ed_title_lbl, "揀終點站 (目的地)");
        if (ln) {
            for (size_t i = 0; i < ln->station_count; i++) {
                if (strcmp(ln->stations[i].code, s_ed_mtr_orig) == 0) {
                    continue;
                }
                char lbl[64];
                snprintf(lbl, sizeof(lbl), "往 %s", ln->stations[i].name_tc);
                add_list_row_btn(s_ed_body, lbl, COL_CARD, on_ed_mtr_dest, (void *)(intptr_t)i);
            }
        }
    } else if (s_ed_step == ED_BUS_KEYPAD) {
        lv_label_set_text(s_ed_title_lbl, s_ed_op == HK_OP_KMB ? "九巴：輸入路線" : "城巴：輸入路線");

        lv_obj_t *box = lv_obj_create(s_ed_body);
        lv_obj_set_size(box, 290, 42);
        lv_obj_set_style_bg_color(box, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(COL_ACCENT), 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_radius(box, 10, 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

        s_ed_keypad_preview = lv_label_create(box);
        lv_obj_set_style_text_font(s_ed_keypad_preview, ui_font20(), 0);
        lv_obj_set_style_text_color(s_ed_keypad_preview, lv_color_hex(COL_TEXT), 0);
        lv_label_set_text(s_ed_keypad_preview, s_ed_bus_route[0] ? s_ed_bus_route : "輸入路線 (如 1A)");
        lv_obj_center(s_ed_keypad_preview);

        static const char *const NUM_KEYS[4][4] = {
            {"1", "2", "3", "A"},
            {"4", "5", "6", "X"},
            {"7", "8", "9", "P"},
            {"MODE", "0", "DEL", "OK"},
        };
        static const char *const ALPHA_KEYS[4][5] = {
            {"B", "C", "D", "E", "F"},
            {"G", "H", "K", "M", "N"},
            {"R", "S", "T", "W", "DEL"},
            {"MODE", "A", "P", "X", "OK"},
        };

        int cols = s_ed_bus_alpha_mode ? 5 : 4;
        int key_w = s_ed_bus_alpha_mode ? 54 : 68;
        for (int r = 0; r < 4; r++) {
            lv_obj_t *row = lv_obj_create(s_ed_body);
            lv_obj_set_size(row, 304, 46);
            lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(row, 0, 0);
            lv_obj_set_style_pad_all(row, 0, 0);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(row, 6, 0);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

            for (int c = 0; c < cols; c++) {
                const char *code = s_ed_bus_alpha_mode ? ALPHA_KEYS[r][c] : NUM_KEYS[r][c];
                const char *disp = code;
                uint32_t bg = COL_BTN;
                if (strcmp(code, "MODE") == 0) {
                    disp = s_ed_bus_alpha_mode ? "123" : "ABC";
                    bg = 0x30363D;
                } else if (strcmp(code, "DEL") == 0) {
                    disp = LV_SYMBOL_BACKSPACE;
                    bg = 0x30363D;
                } else if (strcmp(code, "OK") == 0) {
                    disp = LV_SYMBOL_OK;
                    bg = COL_ACCENT;
                }
                make_pill_btn(row, key_w, 42, bg, disp, ui_font16(), on_ed_bus_key, (void *)code);
            }
        }
    } else if (s_ed_step == ED_BUS_DIR) {
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "%s %s：揀方向", s_ed_op == HK_OP_KMB ? "九巴" : "城巴", s_ed_bus_route);
        lv_label_set_text(s_ed_title_lbl, hdr);
        hk_transit_lookup_dirs_res_t res = {0};
        hk_transit_net_get_bus_dirs(&res);
        if (res.busy) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font16(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_DIM), 0);
            lv_label_set_text(l, "查詢路線方向中…");
        } else if (!res.ok) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font16(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_ETA_SOON), 0);
            lv_label_set_text(l, res.error[0] ? res.error : "查詢失敗");
        } else {
            s_ed_waiting_dirs = false;
            for (int i = 0; i < res.dir_count; i++) {
                char txt[128];
                snprintf(txt, sizeof(txt), "往 %s", res.dirs[i].dest_tc);
                add_list_row_btn(s_ed_body, txt, COL_CARD, on_ed_bus_dir_pick, (void *)(intptr_t)i);
            }
        }
    } else if (s_ed_step == ED_BUS_STOP) {
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "%s 揀上車站", s_ed_bus_route);
        lv_label_set_text(s_ed_title_lbl, hdr);
        hk_transit_lookup_stops_res_t res = {0};
        hk_transit_net_get_bus_stops(&res);
        if (res.busy) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font16(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_DIM), 0);
            lv_label_set_text(l, "載入車站名稱中…");
        } else if (!res.ok) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font16(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_ETA_SOON), 0);
            lv_label_set_text(l, res.error[0] ? res.error : "載入車站失敗");
        } else {
            s_ed_waiting_stops = false;
            for (int i = 0; i < res.count; i++) {
                char txt[96];
                snprintf(txt, sizeof(txt), "%u. %s",
                         (unsigned)(res.page * HK_TRANSIT_PAGE_STOPS + i + 1),
                         res.items[i].name_tc);
                add_list_row_btn(s_ed_body, txt, COL_CARD, on_ed_bus_stop_pick, (void *)(intptr_t)i);
            }
            lv_obj_t *nav = lv_obj_create(s_ed_body);
            lv_obj_set_size(nav, 310, 42);
            lv_obj_set_style_bg_opa(nav, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(nav, 0, 0);
            lv_obj_set_style_pad_all(nav, 0, 0);
            lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(nav, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_remove_flag(nav, LV_OBJ_FLAG_SCROLLABLE);

            make_pill_btn(nav, 92, 36, COL_BTN, LV_SYMBOL_LEFT " 上頁", ui_font16(), on_ed_bus_page, (void *)(intptr_t)-1);
            lv_obj_t *pg = lv_label_create(nav);
            lv_obj_set_style_text_font(pg, ui_font16(), 0);
            lv_obj_set_style_text_color(pg, lv_color_hex(COL_DIM), 0);
            char pbuf[24];
            unsigned from = res.page * HK_TRANSIT_PAGE_STOPS + 1;
            unsigned to = from + res.count - 1;
            snprintf(pbuf, sizeof(pbuf), "%u-%u/%u", from, to, (unsigned)res.total_stops);
            lv_label_set_text(pg, pbuf);
            make_pill_btn(nav, 92, 36, COL_BTN, "下頁 " LV_SYMBOL_RIGHT, ui_font16(), on_ed_bus_page, (void *)(intptr_t)1);
        }
    }
}

static void render_main_cards(void)
{
    if (!s_tile) {
        return;
    }
    hk_transit_cfg_t cfg;
    hk_transit_config_get(&cfg);
    hk_transit_eta_t etas[HK_TRANSIT_TOTAL_SLOTS] = {0};
    bool refreshing = false;
    int64_t last_ok_ms = 0;
    hk_transit_net_get_snapshot(etas, &refreshing, &last_ok_ms);

    uint8_t prof = cfg.active_profile;
    lv_label_set_text(s_prof_lbl, prof == 0 ? "返工組  " LV_SYMBOL_LOOP : "放工組  " LV_SYMBOL_LOOP);

    if (!muse_wifi_connected()) {
        lv_label_set_text(s_status_lbl, "未連 Wi-Fi");
    } else if (refreshing) {
        lv_label_set_text(s_status_lbl, "更新班次中…");
    } else if (last_ok_ms > 0) {
        int64_t age_s = (esp_timer_get_time() / 1000 - last_ok_ms) / 1000;
        if (age_s < 5) {
            lv_label_set_text(s_status_lbl, "剛更新 · 點擊卡片報站");
        } else {
            char st[48];
            snprintf(st, sizeof(st), "%lld秒前更新", (long long)age_s);
            lv_label_set_text(s_status_lbl, st);
        }
    } else {
        lv_label_set_text(s_status_lbl, "香港實時到站");
    }

    int base = (int)prof * HK_TRANSIT_SLOTS_PER_PROF;
    for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
        const hk_transit_slot_t *s = &cfg.slots[base + i];
        const hk_transit_eta_t *e = &etas[base + i];
        card_ui_t *c = &s_cards[i];

        if (s->op == HK_OP_EMPTY) {
            lv_obj_set_style_bg_color(c->badge, lv_color_hex(COL_BTN), 0);
            lv_label_set_text(c->badge_lbl, "--");
            lv_label_set_text(c->title_lbl, "空位 (按「編輯」加入)");
            lv_obj_set_style_text_color(c->eta_lbl, lv_color_hex(COL_DIM), 0);
            lv_label_set_text(c->eta_lbl, "");
            lv_obj_add_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN);
            continue;
        }

        uint32_t bcol = COL_KMB;
        char btxt[20];
        if (s->op == HK_OP_KMB) {
            bcol = COL_KMB;
            snprintf(btxt, sizeof(btxt), "%s", s->route);
            lv_obj_add_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN);
        } else if (s->op == HK_OP_CTB) {
            bcol = COL_CTB;
            snprintf(btxt, sizeof(btxt), "%s", s->route);
            lv_obj_add_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN);
        } else {
            const hk_mtr_line_t *ln = hk_mtr_find_line(s->route);
            bcol = ln ? ln->color_hex : COL_MTR_DEF;
            snprintf(btxt, sizeof(btxt), "%s", s->route);
            lv_obj_remove_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_style_bg_color(c->badge, lv_color_hex(bcol), 0);
        lv_label_set_text(c->badge_lbl, btxt);

        const char *dest = (e->dest_live[0]) ? e->dest_live : s->dest_name;
        char title[128];
        if (s->stop_name[0] && dest && dest[0]) {
            snprintf(title, sizeof(title), "%s > %s", s->stop_name, dest);
        } else if (dest && dest[0]) {
            snprintf(title, sizeof(title), "往 %s", dest);
        } else {
            snprintf(title, sizeof(title), "%s", s->stop_name);
        }
        lv_label_set_text(c->title_lbl, title);

        char eta_str[80];
        uint32_t ecol = COL_TEXT;
        if (e->status == HK_ETA_OK && e->count > 0) {
            if (e->eta_min[0] <= 0) {
                ecol = COL_ETA_NOW;
                snprintf(eta_str, sizeof(eta_str), "即將到達");
            } else {
                ecol = (e->eta_min[0] <= 3) ? COL_ETA_NOW : COL_ETA_SOON;
                snprintf(eta_str, sizeof(eta_str), "%d 分", (int)e->eta_min[0]);
            }
            for (int k = 1; k < e->count && k < HK_TRANSIT_MAX_ETAS; k++) {
                char more[20];
                snprintf(more, sizeof(more), " · %d 分", (int)e->eta_min[k]);
                strlcat(eta_str, more, sizeof(eta_str));
            }
            if (s->op == HK_OP_MTR && e->plat[0]) {
                char pl[16];
                snprintf(pl, sizeof(pl), "  %s月台", e->plat);
                strlcat(eta_str, pl, sizeof(eta_str));
            }
        } else if (e->status == HK_ETA_LOADING || (e->status == HK_ETA_IDLE && refreshing)) {
            ecol = COL_DIM;
            copy_str(eta_str, sizeof(eta_str), "查詢中…");
        } else if (e->status == HK_ETA_NO_SERVICE) {
            ecol = COL_DIM;
            copy_str(eta_str, sizeof(eta_str), e->remark[0] ? e->remark : "暫無班次");
        } else if (e->status == HK_ETA_ERROR) {
            ecol = COL_DIM;
            copy_str(eta_str, sizeof(eta_str), e->remark[0] ? e->remark : "暫時無法更新");
        } else {
            ecol = COL_DIM;
            copy_str(eta_str, sizeof(eta_str), "按更新查詢");
        }
        lv_obj_set_style_text_color(c->eta_lbl, lv_color_hex(ecol), 0);
        lv_label_set_text(c->eta_lbl, eta_str);
    }
}

static void ui_poll_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_tile) {
        return;
    }

    if (atomic_exchange(&s_voice_done_flag, false)) {
        if (s_voice_done_ok && s_voice_done_text[0]) {
            if (s_voice_overlay) {
                char heard[256];
                snprintf(heard, sizeof(heard), "聽到：「%s」\n正在查詢並廣東話報站…", s_voice_done_text);
                lv_label_set_text(s_voice_status_lbl, LV_SYMBOL_VOLUME_MAX " 查詢中…");
                lv_label_set_text(s_voice_heard_lbl, heard);
            }
            hk_transit_net_handle_voice_query(s_voice_done_text);
            if (s_voice_overlay) {
                lv_obj_add_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN);
            }
        } else if (s_voice_overlay) {
            lv_label_set_text(s_voice_status_lbl, "聽唔清楚，請再試");
            lv_label_set_text(s_voice_heard_lbl, "點一下關閉");
        }
    }

    bool dirty = atomic_exchange(&s_dirty, false);
    if (dirty) {
        if (s_ed_step == ED_BUS_DIR && s_ed_waiting_dirs) {
            render_editor_step();
        } else if (s_ed_step == ED_BUS_STOP && s_ed_waiting_stops) {
            render_editor_step();
        } else if (s_ed_step == ED_CLOSED) {
            render_main_cards();
        }
    }

    /* Auto-refresh every 45 s ONLY while Screen 4 is visible and editor closed. */
    if (atomic_load(&s_visible) && s_ed_step == ED_CLOSED && !atomic_load(&s_voice_active)) {
        int64_t now = esp_timer_get_time() / 1000;
        if (s_last_auto_ms == 0 || (now - s_last_auto_ms) >= AUTO_REFRESH_MS) {
            s_last_auto_ms = now;
            hk_transit_net_request_refresh();
        }
    }
}

void hk_transit_ui_mark_dirty(void)
{
    atomic_store(&s_dirty, true);
}

void hk_transit_ui_set_visible(bool visible)
{
    bool prev = atomic_exchange(&s_visible, visible);
    if (visible && !prev) {
        s_last_auto_ms = esp_timer_get_time() / 1000;
        atomic_store(&s_dirty, true);
        hk_transit_net_request_refresh();
    } else if (!visible && prev) {
        if (atomic_load(&s_voice_active)) {
#if CONFIG_MUSE_DICTATION_FIELD
            muse_voice_stop_dictation();
#endif
        }
    }
}

bool hk_transit_ui_in_subpage(void)
{
    return (s_ed_step != ED_CLOSED) || atomic_load(&s_voice_active);
}

void hk_transit_ui_build(lv_obj_t *tile)
{
    s_tile = tile;
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);

    /* Main circular-safe container (466x466 AMOLED). */
    s_main_box = lv_obj_create(tile);
    lv_obj_set_size(s_main_box, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(s_main_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_main_box, 0, 0);
    lv_obj_set_style_pad_all(s_main_box, 0, 0);
    lv_obj_remove_flag(s_main_box, LV_OBJ_FLAG_SCROLLABLE);

    /* Top profile switch pill (safe inside top arc). */
    s_prof_btn = lv_button_create(s_main_box);
    lv_obj_set_size(s_prof_btn, 168, 34);
    lv_obj_align(s_prof_btn, LV_ALIGN_TOP_MID, 0, 22);
    lv_obj_set_style_bg_color(s_prof_btn, lv_color_hex(COL_BTN), 0);
    lv_obj_set_style_radius(s_prof_btn, 17, 0);
    lv_obj_set_style_border_width(s_prof_btn, 1, 0);
    lv_obj_set_style_border_color(s_prof_btn, lv_color_hex(COL_ACCENT), 0);
    lv_obj_set_style_shadow_width(s_prof_btn, 0, 0);
    lv_obj_add_event_cb(s_prof_btn, on_profile_toggle, LV_EVENT_CLICKED, NULL);

    s_prof_lbl = lv_label_create(s_prof_btn);
    lv_obj_set_style_text_font(s_prof_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_prof_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_center(s_prof_lbl);

    s_status_lbl = lv_label_create(s_main_box);
    lv_obj_set_style_text_font(s_status_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_status_lbl, lv_color_hex(COL_DIM), 0);
    lv_obj_align(s_status_lbl, LV_ALIGN_TOP_MID, 0, 60);
    lv_label_set_text(s_status_lbl, "香港實時到站");

    /* 4 route cards stacked cleanly inside safe circle chords. */
    static const int32_t CARD_Y[HK_TRANSIT_SLOTS_PER_PROF] = {86, 154, 222, 290};
    static const int32_t CARD_W[HK_TRANSIT_SLOTS_PER_PROF] = {340, 386, 386, 340};

    for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
        card_ui_t *c = &s_cards[i];
        c->card = lv_obj_create(s_main_box);
        lv_obj_set_size(c->card, CARD_W[i], 62);
        lv_obj_align(c->card, LV_ALIGN_TOP_MID, 0, CARD_Y[i]);
        lv_obj_set_style_bg_color(c->card, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_opa(c->card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c->card, 14, 0);
        lv_obj_set_style_border_width(c->card, 1, 0);
        lv_obj_set_style_border_color(c->card, lv_color_hex(COL_CARD_BORDER), 0);
        lv_obj_set_style_pad_all(c->card, 0, 0);
        lv_obj_remove_flag(c->card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(c->card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c->card, on_card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        c->badge = lv_obj_create(c->card);
        lv_obj_set_size(c->badge, 66, 42);
        lv_obj_align(c->badge, LV_ALIGN_LEFT_MID, 8, 0);
        lv_obj_set_style_radius(c->badge, 10, 0);
        lv_obj_set_style_border_width(c->badge, 0, 0);
        lv_obj_set_style_pad_all(c->badge, 0, 0);
        lv_obj_remove_flag(c->badge, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(c->badge, LV_OBJ_FLAG_CLICKABLE);

        c->badge_lbl = lv_label_create(c->badge);
        lv_obj_set_style_text_font(c->badge_lbl, ui_font16(), 0);
        lv_obj_set_style_text_color(c->badge_lbl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_center(c->badge_lbl);

        c->title_lbl = lv_label_create(c->card);
        lv_obj_set_width(c->title_lbl, CARD_W[i] - 122);
        lv_label_set_long_mode(c->title_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(c->title_lbl, ui_font16(), 0);
        lv_obj_set_style_text_color(c->title_lbl, lv_color_hex(COL_TEXT), 0);
        lv_obj_align(c->title_lbl, LV_ALIGN_TOP_LEFT, 82, 8);

        c->eta_lbl = lv_label_create(c->card);
        lv_obj_set_width(c->eta_lbl, CARD_W[i] - 122);
        lv_label_set_long_mode(c->eta_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(c->eta_lbl, ui_font16(), 0);
        lv_obj_align(c->eta_lbl, LV_ALIGN_BOTTOM_LEFT, 82, -8);

        /* Compact MTR direction flip button on right edge of card. */
        c->flip_btn = make_pill_btn(c->card, 34, 34, COL_BTN, LV_SYMBOL_LOOP, ui_font16(),
                                    on_mtr_flip_clicked, (void *)(intptr_t)i);
        lv_obj_align(c->flip_btn, LV_ALIGN_RIGHT_MID, -6, 0);
        lv_obj_add_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN);
    }

    /* Bottom action bar above page dots. */
    lv_obj_t *bar = lv_obj_create(s_main_box);
    lv_obj_set_size(bar, 300, 48);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -48);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 8, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    make_pill_btn(bar, 68, 42, COL_BTN, LV_SYMBOL_REFRESH, ui_font16(), on_refresh_clicked, NULL);
    make_pill_btn(bar, 68, 42, COL_VOICE_REC, LV_SYMBOL_AUDIO, ui_font16(), on_voice_btn_clicked, NULL);
    make_pill_btn(bar, 68, 42, COL_ACCENT, LV_SYMBOL_VOLUME_MAX, ui_font16(), on_speak_all_clicked, NULL);
    make_pill_btn(bar, 68, 42, COL_BTN, LV_SYMBOL_SETTINGS, ui_font16(), on_edit_btn_clicked, NULL);

    /* Voice query modal overlay (hidden by default). */
    s_voice_overlay = lv_obj_create(tile);
    lv_obj_set_size(s_voice_overlay, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_voice_overlay, lv_color_hex(0x0B0F14), 0);
    lv_obj_set_style_bg_opa(s_voice_overlay, LV_OPA_90, 0);
    lv_obj_set_style_border_width(s_voice_overlay, 0, 0);
    lv_obj_remove_flag(s_voice_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_voice_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_voice_overlay, on_voice_overlay_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN);

    s_voice_status_lbl = lv_label_create(s_voice_overlay);
    lv_obj_set_style_text_font(s_voice_status_lbl, ui_font20(), 0);
    lv_obj_set_style_text_color(s_voice_status_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_align(s_voice_status_lbl, LV_ALIGN_CENTER, 0, -28);

    s_voice_heard_lbl = lv_label_create(s_voice_overlay);
    lv_obj_set_width(s_voice_heard_lbl, 320);
    lv_obj_set_style_text_align(s_voice_heard_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_voice_heard_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_voice_heard_lbl, lv_color_hex(COL_DIM), 0);
    lv_obj_align(s_voice_heard_lbl, LV_ALIGN_CENTER, 0, 28);

    /* On-device editor overlay (hidden by default). */
    s_ed_overlay = lv_obj_create(tile);
    lv_obj_set_size(s_ed_overlay, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_ed_overlay, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_ed_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_ed_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_ed_overlay, 0, 0);
    lv_obj_remove_flag(s_ed_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *back_btn = make_pill_btn(s_ed_overlay, 84, 34, COL_BTN, LV_SYMBOL_LEFT " 返回",
                                       ui_font16(), on_ed_back, NULL);
    lv_obj_align(back_btn, LV_ALIGN_TOP_MID, 0, 24);

    s_ed_title_lbl = lv_label_create(s_ed_overlay);
    lv_obj_set_style_text_font(s_ed_title_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_ed_title_lbl, lv_color_hex(COL_ACCENT), 0);
    lv_obj_align(s_ed_title_lbl, LV_ALIGN_TOP_MID, 0, 64);

    s_ed_body = lv_obj_create(s_ed_overlay);
    lv_obj_set_size(s_ed_body, 340, 300);
    lv_obj_align(s_ed_body, LV_ALIGN_TOP_MID, 0, 92);
    lv_obj_set_style_bg_opa(s_ed_body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ed_body, 0, 0);
    lv_obj_set_style_pad_all(s_ed_body, 4, 0);
    lv_obj_set_scrollbar_mode(s_ed_body, LV_SCROLLBAR_MODE_AUTO);

    render_main_cards();
    lv_timer_create(ui_poll_timer_cb, UI_POLL_MS, NULL);
    ESP_LOGI(TAG, "Screen 4 HK Transit UI built");
}
