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
#define COL_CTB         0xC97A10
#define COL_MTR_DEF     0x00897B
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
    lv_obj_t *stop_lbl;
    lv_obj_t *dest_lbl;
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
    lv_obj_set_style_radius(btn, h >= 48 ? 14 : (h / 2), 0);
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
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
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
        lv_obj_set_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN, true);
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
    uint8_t global_i = (uint8_t)(prof * HK_TRANSIT_SLOTS_PER_PROF + local_i);
    hk_transit_slot_t s;
    if (hk_transit_config_get_slot(global_i, &s) && s.op != HK_OP_EMPTY) {
        hk_transit_net_request_speak(global_i);
    } else {
        /* Tapping an empty tile jumps directly to adding a route into that slot. */
        s_ed_slot_idx = global_i;
        s_ed_step = ED_PICK_OP;
        if (s_ed_overlay) {
            lv_obj_set_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN, false);
        }
        render_editor_step();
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
            lv_obj_set_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN, false);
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
        lv_obj_set_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN, true);
    }
}

static void on_edit_btn_clicked(lv_event_t *e)
{
    (void)e;
    s_ed_step = ED_PICK_SLOT;
    if (s_ed_overlay) {
        lv_obj_set_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN, false);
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

/* ---- Editor Tile Builders (Adaptive Touch-Friendly Sizing) ---- */

static lv_obj_t *make_tile_btn(lv_obj_t *parent,
                               int32_t w,
                               int32_t h,
                               uint32_t bg_hex,
                               uint32_t border_hex,
                               const char *title,
                               const char *sub,
                               const lv_font_t *title_font,
                               lv_event_cb_t cb,
                               void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    lv_obj_set_style_pad_all(btn, 10, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(btn, 4, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *t = lv_label_create(btn);
    lv_obj_set_width(t, w - 22);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(t, title_font ? title_font : ui_font20(), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(t, title ? title : "");

    if (sub && sub[0]) {
        lv_obj_t *s = lv_label_create(btn);
        lv_obj_set_width(s, w - 22);
        lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(s, ui_font16(), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(COL_DIM), 0);
        lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(s, sub);
    }
    return btn;
}

static void add_stop_row_btn(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 330, 56);
    lv_obj_set_style_bg_color(btn, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 14, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_pad_hor(btn, 14, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_width(lbl, 300);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
    lv_label_set_text(lbl, text);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);
}

static void set_body_grid_wrap(void)
{
    lv_obj_set_flex_flow(s_ed_body, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_ed_body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(s_ed_body, 10, 0);
    lv_obj_set_style_pad_column(s_ed_body, 10, 0);
}

static void set_body_column(int32_t row_gap)
{
    lv_obj_set_flex_flow(s_ed_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ed_body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_ed_body, row_gap, 0);
    lv_obj_set_style_pad_column(s_ed_body, 0, 0);
}

static void render_editor_step(void)
{
    if (!s_ed_overlay || !s_ed_body) {
        return;
    }
    lv_obj_clean(s_ed_body);
    s_ed_keypad_preview = NULL;
    lv_obj_scroll_to_y(s_ed_body, 0, LV_ANIM_OFF);

    if (s_ed_step == ED_PICK_SLOT) {
        /* 4 slots -> 2x2 large near-square tiles. */
        uint8_t prof = hk_transit_config_get_profile();
        lv_label_set_text(s_ed_title_lbl, prof == 0 ? "編輯：返工組" : "編輯：放工組");
        set_body_grid_wrap();
        hk_transit_cfg_t cfg;
        hk_transit_config_get(&cfg);
        int base = (int)prof * HK_TRANSIT_SLOTS_PER_PROF;
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            const hk_transit_slot_t *s = &cfg.slots[base + i];
            char top[48];
            char sub[64];
            uint32_t border = COL_CARD_BORDER;
            if (s->op == HK_OP_EMPTY) {
                snprintf(top, sizeof(top), "第 %d 格", i + 1);
                copy_str(sub, sizeof(sub), "(空位 · 點擊加入)");
            } else {
                const char *opn = (s->op == HK_OP_KMB) ? "九巴" : (s->op == HK_OP_CTB) ? "城巴" : "港鐵";
                if (s->op == HK_OP_KMB) border = COL_KMB;
                else if (s->op == HK_OP_CTB) border = COL_CTB;
                else {
                    const hk_mtr_line_t *ln = hk_mtr_find_line(s->route);
                    border = ln ? ln->color_hex : COL_MTR_DEF;
                }
                snprintf(top, sizeof(top), "%s %s", opn, s->route);
                snprintf(sub, sizeof(sub), "%s", s->stop_name[0] ? s->stop_name : s->dest_name);
            }
            make_tile_btn(s_ed_body, 162, 128, COL_CARD, border, top, sub, ui_font20(),
                          on_ed_pick_slot, (void *)(intptr_t)i);
        }
    } else if (s_ed_step == ED_PICK_OP) {
        /* 4 operator options -> 2x2 large colored near-square tiles. */
        char hdr[48];
        snprintf(hdr, sizeof(hdr), "第 %d 格：揀營運商", (int)(s_ed_slot_idx % HK_TRANSIT_SLOTS_PER_PROF) + 1);
        lv_label_set_text(s_ed_title_lbl, hdr);
        set_body_grid_wrap();
        make_tile_btn(s_ed_body, 162, 128, COL_KMB, COL_KMB, "九巴", "輸入路線", ui_font20(),
                      on_ed_pick_op, (void *)(intptr_t)HK_OP_KMB);
        make_tile_btn(s_ed_body, 162, 128, COL_CTB, COL_CTB, "城巴", "輸入路線", ui_font20(),
                      on_ed_pick_op, (void *)(intptr_t)HK_OP_CTB);
        make_tile_btn(s_ed_body, 162, 128, COL_MTR_DEF, COL_MTR_DEF, "港鐵", "起點至終點", ui_font20(),
                      on_ed_pick_op, (void *)(intptr_t)HK_OP_MTR);
        make_tile_btn(s_ed_body, 162, 128, COL_BTN, COL_CARD_BORDER, LV_SYMBOL_TRASH " 清空", "移除呢格", ui_font20(),
                      on_ed_pick_op, (void *)(intptr_t)HK_OP_EMPTY);
    } else if (s_ed_step == ED_MTR_LINE) {
        /* 10 MTR lines -> 2-column line-colored tiles. */
        lv_label_set_text(s_ed_title_lbl, "港鐵：揀路線");
        set_body_grid_wrap();
        for (size_t i = 0; i < hk_mtr_line_count(); i++) {
            const hk_mtr_line_t *ln = hk_mtr_line_at(i);
            make_tile_btn(s_ed_body, 160, 58, COL_CARD, ln->color_hex, ln->name_tc, NULL, ui_font16(),
                          on_ed_mtr_line, (void *)(intptr_t)i);
        }
    } else if (s_ed_step == ED_MTR_ORIG) {
        const hk_mtr_line_t *ln = hk_mtr_line_at(s_ed_mtr_line);
        lv_label_set_text(s_ed_title_lbl, "揀起點站 (上車站)");
        set_body_grid_wrap();
        if (ln) {
            for (size_t i = 0; i < ln->station_count; i++) {
                make_tile_btn(s_ed_body, 160, 56, COL_CARD, COL_CARD_BORDER, ln->stations[i].name_tc,
                              NULL, ui_font16(), on_ed_mtr_orig, (void *)(intptr_t)i);
            }
        }
    } else if (s_ed_step == ED_MTR_DEST) {
        const hk_mtr_line_t *ln = hk_mtr_line_at(s_ed_mtr_line);
        lv_label_set_text(s_ed_title_lbl, "揀終點站 (目的地)");
        set_body_grid_wrap();
        if (ln) {
            for (size_t i = 0; i < ln->station_count; i++) {
                if (strcmp(ln->stations[i].code, s_ed_mtr_orig) == 0) {
                    continue;
                }
                char lbl[80];
                snprintf(lbl, sizeof(lbl), "往 %s", ln->stations[i].name_tc);
                make_tile_btn(s_ed_body, 160, 56, COL_CARD, ln->color_hex, lbl,
                              NULL, ui_font16(), on_ed_mtr_dest, (void *)(intptr_t)i);
            }
        }
    } else if (s_ed_step == ED_BUS_KEYPAD) {
        lv_label_set_text(s_ed_title_lbl, s_ed_op == HK_OP_KMB ? "九巴：輸入路線" : "城巴：輸入路線");
        set_body_column(6);

        lv_obj_t *box = lv_obj_create(s_ed_body);
        lv_obj_set_size(box, 304, 44);
        lv_obj_set_style_bg_color(box, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(COL_ACCENT), 0);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_radius(box, 12, 0);
        lv_obj_set_flag(box, LV_OBJ_FLAG_SCROLLABLE, false);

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
        int key_w = s_ed_bus_alpha_mode ? 56 : 70;
        for (int r = 0; r < 4; r++) {
            lv_obj_t *row = lv_obj_create(s_ed_body);
            lv_obj_set_size(row, 316, 48);
            lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(row, 0, 0);
            lv_obj_set_style_pad_all(row, 0, 0);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(row, 6, 0);
            lv_obj_set_flag(row, LV_OBJ_FLAG_SCROLLABLE, false);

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
                make_pill_btn(row, key_w, 44, bg, disp, ui_font16(), on_ed_bus_key, (void *)code);
            }
        }
    } else if (s_ed_step == ED_BUS_DIR) {
        /* Bus direction ALWAYS has 1 or 2 choices -> expand to giant tap tiles! */
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "%s %s：揀方向", s_ed_op == HK_OP_KMB ? "九巴" : "城巴", s_ed_bus_route);
        lv_label_set_text(s_ed_title_lbl, hdr);
        set_body_column(14);
        hk_transit_lookup_dirs_res_t res = {0};
        hk_transit_net_get_bus_dirs(&res);
        if (res.busy) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font20(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_DIM), 0);
            lv_label_set_text(l, "查詢路線方向中…");
        } else if (!res.ok) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font20(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_ETA_SOON), 0);
            lv_label_set_text(l, res.error[0] ? res.error : "查詢失敗");
        } else {
            s_ed_waiting_dirs = false;
            uint32_t border = (s_ed_op == HK_OP_KMB) ? COL_KMB : COL_CTB;
            int32_t tile_h = (res.dir_count == 1) ? 200 : 124;
            for (int i = 0; i < res.dir_count; i++) {
                char title[128];
                char sub[128];
                snprintf(title, sizeof(title), "往 %s", res.dirs[i].dest_tc);
                if (res.dirs[i].orig_tc[0]) {
                    snprintf(sub, sizeof(sub), "由 %s 開出", res.dirs[i].orig_tc);
                } else {
                    sub[0] = '\0';
                }
                make_tile_btn(s_ed_body, 330, tile_h, COL_CARD, border, title, sub, ui_font20(),
                              on_ed_bus_dir_pick, (void *)(intptr_t)i);
            }
        }
    } else if (s_ed_step == ED_BUS_STOP) {
        /* 4 stops per page -> 4 generous 56px buttons + bottom pager, zero scrolling needed. */
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "%s 揀上車站", s_ed_bus_route);
        lv_label_set_text(s_ed_title_lbl, hdr);
        set_body_column(6);
        hk_transit_lookup_stops_res_t res = {0};
        hk_transit_net_get_bus_stops(&res);
        if (res.busy) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font20(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_DIM), 0);
            lv_label_set_text(l, "載入車站名稱中…");
        } else if (!res.ok) {
            lv_obj_t *l = lv_label_create(s_ed_body);
            lv_obj_set_style_text_font(l, ui_font20(), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(COL_ETA_SOON), 0);
            lv_label_set_text(l, res.error[0] ? res.error : "載入車站失敗");
        } else {
            s_ed_waiting_stops = false;
            for (int i = 0; i < res.count; i++) {
                char txt[96];
                snprintf(txt, sizeof(txt), "%u. %s",
                         (unsigned)(res.page * HK_TRANSIT_PAGE_STOPS + i + 1),
                         res.items[i].name_tc);
                add_stop_row_btn(s_ed_body, txt, on_ed_bus_stop_pick, (void *)(intptr_t)i);
            }
            lv_obj_t *nav = lv_obj_create(s_ed_body);
            lv_obj_set_size(nav, 330, 46);
            lv_obj_set_style_bg_opa(nav, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(nav, 0, 0);
            lv_obj_set_style_pad_all(nav, 0, 0);
            lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(nav, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_flag(nav, LV_OBJ_FLAG_SCROLLABLE, false);

            make_pill_btn(nav, 102, 42, COL_BTN, LV_SYMBOL_LEFT " 上頁", ui_font16(), on_ed_bus_page, (void *)(intptr_t)-1);
            lv_obj_t *pg = lv_label_create(nav);
            lv_obj_set_style_text_font(pg, ui_font16(), 0);
            lv_obj_set_style_text_color(pg, lv_color_hex(COL_DIM), 0);
            char pbuf[24];
            unsigned from = res.page * HK_TRANSIT_PAGE_STOPS + 1;
            unsigned to = from + res.count - 1;
            snprintf(pbuf, sizeof(pbuf), "%u-%u/%u", from, to, (unsigned)res.total_stops);
            lv_label_set_text(pg, pbuf);
            make_pill_btn(nav, 102, 42, COL_BTN, "下頁 " LV_SYMBOL_RIGHT, ui_font16(), on_ed_bus_page, (void *)(intptr_t)1);
        }
    }
}

static void layout_card_geometry(card_ui_t *c, int32_t x, int32_t y, int32_t w, int32_t h, bool hero)
{
    lv_obj_set_pos(c->card, x, y);
    lv_obj_set_size(c->card, w, h);

    int32_t pad_x = hero ? 14 : 10;
    int32_t inner_w = w - 2 * pad_x;
    int32_t badge_w = hero ? 116 : (w >= 300 ? 108 : 96);
    int32_t badge_h = hero ? 32 : 26;

    lv_obj_set_size(c->badge, badge_w, badge_h);
    lv_obj_align(c->badge, LV_ALIGN_TOP_LEFT, pad_x, hero ? 14 : 8);

    lv_obj_set_size(c->flip_btn, hero ? 44 : 34, hero ? 32 : 26);
    lv_obj_align(c->flip_btn, LV_ALIGN_TOP_RIGHT, -pad_x, hero ? 14 : 8);

    lv_obj_set_width(c->stop_lbl, inner_w);
    lv_obj_set_style_text_font(c->stop_lbl, hero ? ui_font20() : ui_font16(), 0);
    lv_obj_align(c->stop_lbl, LV_ALIGN_TOP_LEFT, pad_x, hero ? 58 : 38);

    lv_obj_set_width(c->dest_lbl, inner_w);
    lv_obj_align(c->dest_lbl, LV_ALIGN_TOP_LEFT, pad_x, hero ? 92 : 60);

    lv_obj_set_width(c->eta_lbl, inner_w);
    lv_obj_set_style_text_font(c->eta_lbl, ui_font20(), 0);
    lv_obj_align(c->eta_lbl, LV_ALIGN_BOTTOM_LEFT, pad_x, hero ? -18 : -10);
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
    int active_idx[HK_TRANSIT_SLOTS_PER_PROF];
    int active_cnt = 0;
    for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
        if (cfg.slots[base + i].op != HK_OP_EMPTY) {
            active_idx[active_cnt++] = i;
        }
    }

    /* Adaptive main screen geometry inside 466x466 round AMOLED bezel:
     * - 1 active route: 1 hero near-square card (320x216)
     * - 2 active routes: 2 generous stacked cards (344x126)
     * - 0, 3, or 4 routes: 2x2 near-square tiles (172x126 each, 356px total width) */
    if (active_cnt == 1) {
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            bool show = (i == active_idx[0]);
            lv_obj_set_flag(s_cards[i].card, LV_OBJ_FLAG_HIDDEN, !show);
            if (show) {
                layout_card_geometry(&s_cards[i], 73, 112, 320, 216, true);
            }
        }
    } else if (active_cnt == 2) {
        int pos_slot = 0;
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            bool show = (cfg.slots[base + i].op != HK_OP_EMPTY);
            lv_obj_set_flag(s_cards[i].card, LV_OBJ_FLAG_HIDDEN, !show);
            if (show) {
                layout_card_geometry(&s_cards[i], 61, pos_slot == 0 ? 90 : 226, 344, 126, false);
                pos_slot++;
            }
        }
    } else {
        static const int32_t TILE_X[4] = {55, 239, 55, 239};
        static const int32_t TILE_Y[4] = {90, 90, 226, 226};
        for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
            lv_obj_set_flag(s_cards[i].card, LV_OBJ_FLAG_HIDDEN, false);
            layout_card_geometry(&s_cards[i], TILE_X[i], TILE_Y[i], 172, 126, false);
        }
    }

    bool compact_tile = (active_cnt != 1 && active_cnt != 2);
    for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
        const hk_transit_slot_t *s = &cfg.slots[base + i];
        const hk_transit_eta_t *e = &etas[base + i];
        card_ui_t *c = &s_cards[i];

        if (s->op == HK_OP_EMPTY) {
            lv_obj_set_style_bg_color(c->badge, lv_color_hex(COL_BTN), 0);
            lv_label_set_text(c->badge_lbl, "+ 加入");
            lv_label_set_text(c->stop_lbl, "空位");
            lv_label_set_text(c->dest_lbl, "點擊加入路線");
            lv_obj_set_style_text_color(c->eta_lbl, lv_color_hex(COL_DIM), 0);
            lv_label_set_text(c->eta_lbl, "");
            lv_obj_set_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN, true);
            continue;
        }

        uint32_t bcol = COL_KMB;
        char btxt[32];
        if (s->op == HK_OP_KMB) {
            bcol = COL_KMB;
            snprintf(btxt, sizeof(btxt), "九巴 %s", s->route);
            lv_obj_set_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN, true);
        } else if (s->op == HK_OP_CTB) {
            bcol = COL_CTB;
            snprintf(btxt, sizeof(btxt), "城巴 %s", s->route);
            lv_obj_set_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN, true);
        } else {
            const hk_mtr_line_t *ln = hk_mtr_find_line(s->route);
            bcol = ln ? ln->color_hex : COL_MTR_DEF;
            snprintf(btxt, sizeof(btxt), "%s", ln ? ln->name_tc : s->route);
            lv_obj_set_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN, false);
        }
        lv_obj_set_style_bg_color(c->badge, lv_color_hex(bcol), 0);
        lv_label_set_text(c->badge_lbl, btxt);

        lv_label_set_text(c->stop_lbl, s->stop_name[0] ? s->stop_name : s->stop_id);

        const char *dest = (e->dest_live[0]) ? e->dest_live : s->dest_name;
        char dest_buf[72];
        if (dest && dest[0]) {
            snprintf(dest_buf, sizeof(dest_buf), "往 %s", dest);
        } else {
            dest_buf[0] = '\0';
        }
        lv_label_set_text(c->dest_lbl, dest_buf);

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
            int show_n = compact_tile ? 2 : HK_TRANSIT_MAX_ETAS;
            for (int k = 1; k < e->count && k < show_n; k++) {
                char more[20];
                snprintf(more, sizeof(more), compact_tile ? "·%d分" : " · %d 分", (int)e->eta_min[k]);
                strlcat(eta_str, more, sizeof(eta_str));
            }
            if (!compact_tile && s->op == HK_OP_MTR && e->plat[0]) {
                char pl[16];
                snprintf(pl, sizeof(pl), "  %s台", e->plat);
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
            copy_str(eta_str, sizeof(eta_str), e->remark[0] ? e->remark : "連線失敗");
        } else {
            ecol = COL_DIM;
            copy_str(eta_str, sizeof(eta_str), "按更新");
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
                lv_obj_set_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN, true);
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
    lv_obj_set_flag(tile, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);

    /* Main circular-safe container (466x466 AMOLED). */
    s_main_box = lv_obj_create(tile);
    lv_obj_set_size(s_main_box, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(s_main_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_main_box, 0, 0);
    lv_obj_set_style_pad_all(s_main_box, 0, 0);
    lv_obj_set_flag(s_main_box, LV_OBJ_FLAG_SCROLLABLE, false);

    /* Top profile switch pill (safe inside top arc). */
    s_prof_btn = lv_button_create(s_main_box);
    lv_obj_set_size(s_prof_btn, 176, 34);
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
    lv_obj_align(s_status_lbl, LV_ALIGN_TOP_MID, 0, 62);
    lv_label_set_text(s_status_lbl, "香港實時到站");

    /* 4 adaptive near-square route tiles (positioned dynamically in render_main_cards). */
    for (int i = 0; i < HK_TRANSIT_SLOTS_PER_PROF; i++) {
        card_ui_t *c = &s_cards[i];
        c->card = lv_obj_create(s_main_box);
        lv_obj_set_style_bg_color(c->card, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_opa(c->card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c->card, 18, 0);
        lv_obj_set_style_border_width(c->card, 1, 0);
        lv_obj_set_style_border_color(c->card, lv_color_hex(COL_CARD_BORDER), 0);
        lv_obj_set_style_pad_all(c->card, 0, 0);
        lv_obj_set_flag(c->card, LV_OBJ_FLAG_SCROLLABLE, false);
        lv_obj_set_flag(c->card, LV_OBJ_FLAG_CLICKABLE, true);
        lv_obj_add_event_cb(c->card, on_card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        c->badge = lv_obj_create(c->card);
        lv_obj_set_style_radius(c->badge, 8, 0);
        lv_obj_set_style_border_width(c->badge, 0, 0);
        lv_obj_set_style_pad_all(c->badge, 0, 0);
        lv_obj_set_flag(c->badge, LV_OBJ_FLAG_SCROLLABLE, false);
        lv_obj_set_flag(c->badge, LV_OBJ_FLAG_CLICKABLE, false);

        c->badge_lbl = lv_label_create(c->badge);
        lv_obj_set_style_text_font(c->badge_lbl, ui_font16(), 0);
        lv_obj_set_style_text_color(c->badge_lbl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_center(c->badge_lbl);

        c->stop_lbl = lv_label_create(c->card);
        lv_label_set_long_mode(c->stop_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(c->stop_lbl, ui_font16(), 0);
        lv_obj_set_style_text_color(c->stop_lbl, lv_color_hex(COL_TEXT), 0);

        c->dest_lbl = lv_label_create(c->card);
        lv_label_set_long_mode(c->dest_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(c->dest_lbl, ui_font16(), 0);
        lv_obj_set_style_text_color(c->dest_lbl, lv_color_hex(COL_DIM), 0);

        c->eta_lbl = lv_label_create(c->card);
        lv_label_set_long_mode(c->eta_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(c->eta_lbl, ui_font20(), 0);

        c->flip_btn = make_pill_btn(c->card, 34, 26, COL_BTN, LV_SYMBOL_LOOP, ui_font16(),
                                    on_mtr_flip_clicked, (void *)(intptr_t)i);
        lv_obj_set_flag(c->flip_btn, LV_OBJ_FLAG_HIDDEN, true);
    }

    /* Bottom action bar above page dots. */
    lv_obj_t *bar = lv_obj_create(s_main_box);
    lv_obj_set_size(bar, 296, 48);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -48);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 8, 0);
    lv_obj_set_flag(bar, LV_OBJ_FLAG_SCROLLABLE, false);

    make_pill_btn(bar, 66, 42, COL_BTN, LV_SYMBOL_REFRESH, ui_font16(), on_refresh_clicked, NULL);
    make_pill_btn(bar, 66, 42, COL_VOICE_REC, LV_SYMBOL_AUDIO, ui_font16(), on_voice_btn_clicked, NULL);
    make_pill_btn(bar, 66, 42, COL_ACCENT, LV_SYMBOL_VOLUME_MAX, ui_font16(), on_speak_all_clicked, NULL);
    make_pill_btn(bar, 66, 42, COL_BTN, LV_SYMBOL_SETTINGS, ui_font16(), on_edit_btn_clicked, NULL);

    /* Voice query modal overlay (hidden by default). */
    s_voice_overlay = lv_obj_create(tile);
    lv_obj_set_size(s_voice_overlay, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_voice_overlay, lv_color_hex(0x0B0F14), 0);
    lv_obj_set_style_bg_opa(s_voice_overlay, LV_OPA_90, 0);
    lv_obj_set_style_border_width(s_voice_overlay, 0, 0);
    lv_obj_set_flag(s_voice_overlay, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_flag(s_voice_overlay, LV_OBJ_FLAG_CLICKABLE, true);
    lv_obj_add_event_cb(s_voice_overlay, on_voice_overlay_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_set_flag(s_voice_overlay, LV_OBJ_FLAG_HIDDEN, true);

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
    lv_obj_set_flag(s_ed_overlay, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_flag(s_ed_overlay, LV_OBJ_FLAG_HIDDEN, true);

    lv_obj_t *back_btn = make_pill_btn(s_ed_overlay, 92, 36, COL_BTN, LV_SYMBOL_LEFT " 返回",
                                       ui_font16(), on_ed_back, NULL);
    lv_obj_align(back_btn, LV_ALIGN_TOP_MID, 0, 22);

    s_ed_title_lbl = lv_label_create(s_ed_overlay);
    lv_obj_set_style_text_font(s_ed_title_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_ed_title_lbl, lv_color_hex(COL_ACCENT), 0);
    lv_obj_align(s_ed_title_lbl, LV_ALIGN_TOP_MID, 0, 64);

    s_ed_body = lv_obj_create(s_ed_overlay);
    lv_obj_set_size(s_ed_body, 356, 312);
    lv_obj_align(s_ed_body, LV_ALIGN_TOP_MID, 0, 92);
    lv_obj_set_style_bg_opa(s_ed_body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ed_body, 0, 0);
    lv_obj_set_style_pad_all(s_ed_body, 4, 0);
    lv_obj_set_scrollbar_mode(s_ed_body, LV_SCROLLBAR_MODE_AUTO);

    render_main_cards();
    lv_timer_create(ui_poll_timer_cb, UI_POLL_MS, NULL);
    ESP_LOGI(TAG, "Screen 4 HK Transit adaptive tile UI built");
}
