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

#include "hk_weather_ui.h"

#include "sdkconfig.h"

#if !CONFIG_MUSE_UI_FREEINK

#include "hk_weather_config.h"
#include "hk_weather_db.h"
#include "hk_weather_net.h"
#include "hk_weather_parse.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "muse_lang.h"
#include "muse_wifi.h"

static const char *TAG = "hk_weather_ui";

#define UI_POLL_MS          250
#define COUNTDOWN_TICK_MS   30000LL
#define MANUAL_COOLDOWN_MS  8000LL
#define STATUS_HINT_MS      2000LL
#define STALE_AGE_MIN       90LL
#define PICKER_PER_PAGE     4u

#define COL_BG              0x000000
#define COL_CARD            0x161B22
#define COL_CARD_BORDER     0x2B333E
#define COL_BTN             0x1F2733
#define COL_ACCENT          0x0284C7
#define COL_TEAL            0x0F766E
#define COL_TEAL_BORDER     0x2DD4BF
#define COL_GOLD            0xF59E0B
#define COL_WARN_INFO       0x475569
#define COL_WARN_AMBER      0xD97706
#define COL_WARN_RED        0xDC2626
#define COL_TEXT            0xF0F6FC
#define COL_DIM_LIGHT       0xC9D1D9
#define COL_DIM             0x8B949E

typedef enum {
    PICK_CLOSED = 0,
    PICK_REGION = 1,
    PICK_DISTRICT = 2,
} picker_step_t;

typedef enum {
    HINT_NONE = 0,
    HINT_COOLDOWN = 1,
    HINT_VOICE_BUSY = 2,
} ui_hint_kind_t;

typedef struct {
    lv_obj_t *card;
    lv_obj_t *week_lbl;
    lv_obj_t *psr_dot;
    lv_obj_t *cond_lbl;
    lv_obj_t *range_lbl;
} fc_card_ui_t;

static lv_timer_t *s_poll_timer;

/* Main panoramic screen widgets */
static lv_obj_t *s_main;
static lv_obj_t *s_dist_lbl;
static lv_obj_t *s_warn_pill;
static lv_obj_t *s_warn_lbl;
static lv_obj_t *s_temp_lbl;
static lv_obj_t *s_cond_lbl;
static lv_obj_t *s_rain_uv_lbl;
static lv_obj_t *s_fresh_lbl;
static lv_obj_t *s_sunset_card;
static lv_obj_t *s_sunset_lbl;
static fc_card_ui_t s_fc_cards[HK_WEATHER_FORECAST_DAYS];
static lv_obj_t *s_speak_lbl;
static lv_obj_t *s_refresh_lbl;

/* 2-step zero-scroll 18-district picker widgets */
static lv_obj_t *s_picker;
static lv_obj_t *s_pick_title_lbl;
static lv_obj_t *s_region_btns[HK_REGION_COUNT];
static lv_obj_t *s_region_lbls[HK_REGION_COUNT];
static lv_obj_t *s_dist_grid_btns[PICKER_PER_PAGE];
static lv_obj_t *s_dist_grid_lbls[PICKER_PER_PAGE];
static uint8_t s_dist_slot_idx[PICKER_PER_PAGE];
static lv_obj_t *s_page_row;
static lv_obj_t *s_prev_lbl;
static lv_obj_t *s_page_lbl;
static lv_obj_t *s_next_lbl;

/* PSRAM-allocated reusable snapshot (never placed on stack). */
static hk_weather_snapshot_t *s_ui_snap;

/* UI-task state */
static picker_step_t s_picker_step = PICK_CLOSED;
static hk_weather_region_t s_picker_region = HK_REGION_KLN;
static uint8_t s_picker_page = 0;
static bool s_show_srs_detail = false;
static int64_t s_last_tick_ms = 0;
static int64_t s_last_manual_req_ms = 0;
static int64_t s_hint_until_ms = 0;
static ui_hint_kind_t s_hint_kind = HINT_NONE;

/* Cross-task flags */
static atomic_bool s_visible = false;
static atomic_bool s_dirty = false;

static const lv_font_t *ui_font14(void)
{
    return muse_lang_montserrat(&lv_font_montserrat_14);
}

static const lv_font_t *ui_font16(void)
{
    return muse_lang_montserrat(&lv_font_montserrat_16);
}

static const lv_font_t *ui_font20(void)
{
    return muse_lang_montserrat(&lv_font_montserrat_20);
}

static const lv_font_t *ui_font28(void)
{
    return muse_lang_montserrat(&lv_font_montserrat_28);
}

static bool is_zh(void)
{
    return muse_lang_is_zh_hk();
}

static int64_t ui_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static uint32_t psr_dot_color(uint8_t psr_level)
{
    switch (psr_level) {
    case 0:  return 0x22C55E; /* low (green) */
    case 1:  return 0x38BDF8; /* medium-low (cyan) */
    case 2:  return 0xF59E0B; /* medium (amber) */
    case 3:  return 0xF97316; /* medium-high (orange-amber) */
    case 4:  return 0xEF4444; /* high (red) */
    default: return 0x30363D;
    }
}

static void format_hhmm(int16_t min_of_day, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    if (min_of_day < 0 || min_of_day >= 1440) {
        snprintf(out, cap, "--:--");
        return;
    }
    snprintf(out, cap, "%02u:%02u", (unsigned)min_of_day / 60u, (unsigned)min_of_day % 60u);
}

static void style_clear_box(lv_obj_t *obj)
{
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flag(obj, LV_OBJ_FLAG_SCROLLABLE, false);
}

static lv_obj_t *make_btn(lv_obj_t *parent,
                          int32_t w,
                          int32_t h,
                          int32_t radius,
                          uint32_t bg_hex,
                          uint32_t border_hex,
                          lv_event_cb_t cb,
                          void *user_data,
                          const lv_font_t *font,
                          lv_obj_t **lbl_out)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, radius, 0);
    lv_obj_set_style_border_width(btn, border_hex ? 1 : 0, 0);
    if (border_hex) {
        lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    }
    lv_obj_set_style_pad_all(btn, 4, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
    }
    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, font ? font : ui_font16(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(lbl);
    if (lbl_out) {
        *lbl_out = lbl;
    }
    return btn;
}

static void render_main(void)
{
    if (!s_main) {
        return;
    }
    if (!s_ui_snap) {
        const bool zh = is_zh();
        lv_label_set_text(s_dist_lbl, "--");
        lv_obj_set_flag(s_warn_pill, LV_OBJ_FLAG_HIDDEN, true);
        lv_label_set_text(s_temp_lbl, "--°C");
        lv_label_set_text(s_cond_lbl, zh ? "記憶體不足" : "Out of memory");
        lv_label_set_text(s_rain_uv_lbl, zh ? "雨量 --" : "Rain --");
        lv_label_set_text(s_fresh_lbl, "--");
        lv_label_set_text(s_sunset_lbl, "--");
        for (int i = 0; i < HK_WEATHER_FORECAST_DAYS; i++) {
            lv_label_set_text(s_fc_cards[i].week_lbl, "--");
            lv_obj_set_style_bg_color(s_fc_cards[i].psr_dot, lv_color_hex(0x30363D), 0);
            lv_label_set_text(s_fc_cards[i].cond_lbl, "--");
            lv_label_set_text(s_fc_cards[i].range_lbl, "--°");
        }
        lv_label_set_text(s_speak_lbl,
                          zh ? LV_SYMBOL_VOLUME_MAX " 播報" : LV_SYMBOL_VOLUME_MAX " Speak");
        lv_label_set_text(s_refresh_lbl, LV_SYMBOL_REFRESH);
        return;
    }

    const bool zh = is_zh();
    uint8_t dist_idx = hk_weather_config_get_district();
    if (dist_idx >= HK_WEATHER_DISTRICT_COUNT) {
        dist_idx = HK_WEATHER_DEFAULT_DISTRICT;
    }
    const hk_weather_district_info_t *dist = hk_weather_db_district(dist_idx);
    int64_t now_ms = 0;
    hk_weather_net_get_snapshot(s_ui_snap, &now_ms);
    const int64_t now_ui = ui_now_ms();
    const bool wifi_ok = muse_wifi_connected();
    const bool in_cooldown = (s_last_manual_req_ms > 0) &&
                             (now_ui >= s_last_manual_req_ms) &&
                             ((now_ui - s_last_manual_req_ms) < MANUAL_COOLDOWN_MS);
    if (s_hint_until_ms > 0 && now_ui >= s_hint_until_ms) {
        s_hint_until_ms = 0;
        s_hint_kind = HINT_NONE;
    }

    char buf[128];

    /* 1. Top district pill */
    snprintf(buf, sizeof(buf), "%s " LV_SYMBOL_DOWN,
             dist ? (zh ? dist->name_zh : dist->name_en) : "--");
    lv_label_set_text(s_dist_lbl, buf);

    /* 2. Warning ribbon (hidden when no active warnings) */
    if (!s_ui_snap->has_warnsum || s_ui_snap->warning_count == 0) {
        lv_obj_set_flag(s_warn_pill, LV_OBJ_FLAG_HIDDEN, true);
    } else {
        const hk_weather_warning_t *w0 = &s_ui_snap->warnings[0];
        uint8_t max_sev = w0->severity;
        if (s_ui_snap->warning_count >= 2) {
            const hk_weather_warning_t *w1 = &s_ui_snap->warnings[1];
            if (w1->severity > max_sev) {
                max_sev = w1->severity;
            }
            snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING " %s · %s",
                     zh ? w0->label_zh : w0->label_en,
                     zh ? w1->label_zh : w1->label_en);
        } else {
            snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING " %s",
                     zh ? w0->label_zh : w0->label_en);
        }
        uint32_t bg = (max_sev >= 2) ? COL_WARN_RED
                    : (max_sev == 1) ? COL_WARN_AMBER
                                     : COL_WARN_INFO;
        lv_obj_set_style_bg_color(s_warn_pill, lv_color_hex(bg), 0);
        lv_label_set_text(s_warn_lbl, buf);
        lv_obj_set_flag(s_warn_pill, LV_OBJ_FLAG_HIDDEN, false);
    }

    /* 3. Hero block */
    int16_t temp_c = 0;
    if (s_ui_snap->has_rhrread && hk_weather_get_district_temp(s_ui_snap, dist_idx, &temp_c)) {
        snprintf(buf, sizeof(buf), "%d°C", (int)temp_c);
    } else {
        snprintf(buf, sizeof(buf), "--°C");
    }
    lv_label_set_text(s_temp_lbl, buf);

    if (s_ui_snap->has_rhrread) {
        const char *cond = hk_weather_db_icon_label(s_ui_snap->icon, zh);
        if (s_ui_snap->has_humidity) {
            snprintf(buf, sizeof(buf), zh ? "%s · 濕度 %d%%" : "%s · RH %d%%",
                     cond, (int)s_ui_snap->humidity_pct);
        } else {
            snprintf(buf, sizeof(buf), "%s", cond);
        }
        lv_label_set_text(s_cond_lbl, buf);

        const hk_weather_dist_reading_t *dr = &s_ui_snap->districts[dist_idx];
        char rain_part[40];
        if (dr->has_rain) {
            snprintf(rain_part, sizeof(rain_part), zh ? "雨量 %dmm" : "Rain %dmm", (int)dr->rain_mm);
        } else {
            snprintf(rain_part, sizeof(rain_part), "%s", zh ? "雨量 --" : "Rain --");
        }
        if (s_ui_snap->has_uv) {
            snprintf(buf, sizeof(buf), "%s · UV %d", rain_part, (int)s_ui_snap->uv_index);
        } else {
            snprintf(buf, sizeof(buf), "%s", rain_part);
        }
        lv_label_set_text(s_rain_uv_lbl, buf);
    } else {
        lv_label_set_text(s_cond_lbl, zh ? "暫無天氣資料" : "No weather data");
        lv_label_set_text(s_rain_uv_lbl, zh ? "雨量 --" : "Rain --");
    }

    if (s_ui_snap->refreshing) {
        lv_label_set_text(s_fresh_lbl, zh ? "更新中…" : "Updating...");
    } else if (s_hint_kind == HINT_COOLDOWN && s_hint_until_ms > 0) {
        if (in_cooldown) {
            int rem_s = (int)((MANUAL_COOLDOWN_MS - (now_ui - s_last_manual_req_ms) + 999LL) / 1000LL);
            if (rem_s < 1) {
                rem_s = 1;
            }
            snprintf(buf, sizeof(buf), zh ? "請 %d 秒後再試" : "Wait %ds", rem_s);
            lv_label_set_text(s_fresh_lbl, buf);
        } else {
            lv_label_set_text(s_fresh_lbl, zh ? "請稍候再更新" : "Wait 8s");
        }
    } else if (s_hint_kind == HINT_VOICE_BUSY && s_hint_until_ms > 0) {
        lv_label_set_text(s_fresh_lbl, zh ? "語音忙線中" : "Voice busy");
    } else if (!s_ui_snap->has_rhrread) {
        if (!wifi_ok) {
            lv_label_set_text(s_fresh_lbl, zh ? "待連接 Wi-Fi" : "Waiting Wi-Fi");
        } else if (s_ui_snap->last_net_error) {
            lv_label_set_text(s_fresh_lbl, zh ? "連線失敗" : "Fetch failed");
        } else {
            lv_label_set_text(s_fresh_lbl, zh ? "待更新" : "Not updated");
        }
    } else {
        int64_t age_min = (now_ms >= s_ui_snap->rhrread_fetched_ms)
            ? (now_ms - s_ui_snap->rhrread_fetched_ms) / 60000LL
            : 0LL;
        if (!wifi_ok) {
            lv_label_set_text(s_fresh_lbl, zh ? "舊資料 · 未連線" : "Stale · Offline");
        } else if (s_ui_snap->last_net_error || age_min >= STALE_AGE_MIN) {
            if (age_min >= 120LL) {
                snprintf(buf, sizeof(buf), zh ? "舊資料 · %lld小時前" : "Stale · %lldh ago",
                         (long long)(age_min / 60LL));
                lv_label_set_text(s_fresh_lbl, buf);
            } else if (age_min >= STALE_AGE_MIN) {
                snprintf(buf, sizeof(buf), zh ? "舊資料 · %lld分前" : "Stale · %lldm ago",
                         (long long)age_min);
                lv_label_set_text(s_fresh_lbl, buf);
            } else {
                lv_label_set_text(s_fresh_lbl, zh ? "舊資料" : "Stale");
            }
        } else if (age_min < 2LL) {
            lv_label_set_text(s_fresh_lbl, zh ? "剛更新" : "Just now");
        } else {
            snprintf(buf, sizeof(buf), zh ? "%lld分前" : "%lldm ago", (long long)age_min);
            lv_label_set_text(s_fresh_lbl, buf);
        }
    }

    /* 4. Tappable Sunset Golden Hour card */
    uint32_t today = 0;
    int16_t now_min = -1;
    bool time_ok = hk_weather_net_get_hkt_now(&today, &now_min);
    hk_weather_sunset_state_t sun;
    memset(&sun, 0, sizeof(sun));
    if (time_ok) {
        hk_weather_compute_sunset(&s_ui_snap->srs, today, now_min, &sun);
    }

    uint32_t sun_border = COL_CARD_BORDER;
    uint32_t sun_text_col = COL_DIM;
    if (!time_ok) {
        lv_label_set_text(s_sunset_lbl, zh ? "等待時間同步" : "Waiting time sync");
    } else if (sun.phase == HK_SUNSET_UNAVAILABLE) {
        lv_label_set_text(s_sunset_lbl, zh ? "暫無日落資料" : "No sunset data");
    } else if (s_show_srs_detail) {
        char t_rise[16];
        char t_tran[16];
        char t_set[16];
        format_hhmm(sun.rise_min, t_rise, sizeof(t_rise));
        format_hhmm(sun.transit_min, t_tran, sizeof(t_tran));
        format_hhmm(sun.set_min, t_set, sizeof(t_set));
        snprintf(buf, sizeof(buf),
                 zh ? "日出 %s · 中天 %s · 日落 %s" : "Rise %s · Noon %s · Set %s",
                 t_rise, t_tran, t_set);
        sun_border = (sun.phase == HK_SUNSET_GOLDEN_HOUR) ? COL_GOLD : COL_CARD_BORDER;
        sun_text_col = COL_TEXT;
        lv_label_set_text(s_sunset_lbl, buf);
    } else if (sun.phase == HK_SUNSET_GOLDEN_HOUR) {
        snprintf(buf, sizeof(buf),
                 zh ? "黃金時間 · 仲有 %d 分" : "Golden Hour · %dm left",
                 (int)sun.mins_remaining);
        sun_border = COL_GOLD;
        sun_text_col = COL_GOLD;
        lv_label_set_text(s_sunset_lbl, buf);
    } else if (sun.phase == HK_SUNSET_COUNTDOWN) {
        char t_set[16];
        format_hhmm(sun.set_min, t_set, sizeof(t_set));
        int h = sun.mins_remaining / 60;
        int m = sun.mins_remaining % 60;
        if (h > 0) {
            snprintf(buf, sizeof(buf),
                     zh ? "日落 %s · 仲有 %dh %dm" : "Sunset %s · %dh %dm",
                     t_set, h, m);
        } else {
            snprintf(buf, sizeof(buf),
                     zh ? "日落 %s · 仲有 %dm" : "Sunset %s · %dm",
                     t_set, m);
        }
        sun_text_col = COL_TEXT;
        lv_label_set_text(s_sunset_lbl, buf);
    } else {
        char t_next[16];
        format_hhmm(sun.next_rise_min, t_next, sizeof(t_next));
        snprintf(buf, sizeof(buf), zh ? "明日日出 %s" : "Next sunrise %s", t_next);
        sun_text_col = COL_DIM_LIGHT;
        lv_label_set_text(s_sunset_lbl, buf);
    }
    lv_obj_set_style_border_color(s_sunset_card, lv_color_hex(sun_border), 0);
    lv_obj_set_style_text_color(s_sunset_lbl, lv_color_hex(sun_text_col), 0);

    /* 5. 3-day forecast cards */
    for (int i = 0; i < HK_WEATHER_FORECAST_DAYS; i++) {
        fc_card_ui_t *c = &s_fc_cards[i];
        if (s_ui_snap->has_fnd && i < s_ui_snap->forecast_count && s_ui_snap->forecast[i].valid) {
            const hk_weather_day_fc_t *fc = &s_ui_snap->forecast[i];
            lv_label_set_text(c->week_lbl, zh ? fc->week_zh : fc->week_en);
            lv_obj_set_style_bg_color(c->psr_dot, lv_color_hex(psr_dot_color(fc->psr_level)), 0);
            lv_label_set_text(c->cond_lbl, hk_weather_db_icon_label(fc->icon, zh));
            snprintf(buf, sizeof(buf), "%d-%d°", (int)fc->min_c, (int)fc->max_c);
            lv_label_set_text(c->range_lbl, buf);
        } else {
            lv_label_set_text(c->week_lbl, "--");
            lv_obj_set_style_bg_color(c->psr_dot, lv_color_hex(0x30363D), 0);
            lv_label_set_text(c->cond_lbl, "--");
            lv_label_set_text(c->range_lbl, "--°");
        }
    }

    /* 6. Bottom actions */
    lv_label_set_text(s_speak_lbl,
                      zh ? LV_SYMBOL_VOLUME_MAX " 播報" : LV_SYMBOL_VOLUME_MAX " Speak");
    if (s_ui_snap->refreshing) {
        lv_label_set_text(s_refresh_lbl, "...");
        lv_obj_set_style_text_color(s_refresh_lbl, lv_color_hex(COL_DIM), 0);
    } else {
        lv_label_set_text(s_refresh_lbl, LV_SYMBOL_REFRESH);
        lv_obj_set_style_text_color(s_refresh_lbl,
                                    lv_color_hex(in_cooldown ? COL_DIM : COL_TEXT), 0);
    }
}

static void render_picker(void)
{
    if (!s_picker || !s_main) {
        return;
    }

    if (s_picker_step == PICK_CLOSED) {
        lv_obj_set_flag(s_picker, LV_OBJ_FLAG_HIDDEN, true);
        lv_obj_set_flag(s_main, LV_OBJ_FLAG_HIDDEN, false);
        render_main();
        return;
    }

    const bool zh = is_zh();
    lv_obj_set_flag(s_main, LV_OBJ_FLAG_HIDDEN, true);
    lv_obj_set_flag(s_picker, LV_OBJ_FLAG_HIDDEN, false);

    if (s_picker_step == PICK_REGION) {
        lv_label_set_text(s_pick_title_lbl, zh ? "選擇地區" : "Select Region");
        uint8_t tmp[HK_WEATHER_DISTRICT_COUNT];
        char rbuf[48];
        for (int r = 0; r < HK_REGION_COUNT; r++) {
            const char *rname = hk_weather_db_region_name((hk_weather_region_t)r, zh);
            uint8_t rcount = hk_weather_db_region_districts((hk_weather_region_t)r, tmp,
                                                            HK_WEATHER_DISTRICT_COUNT);
            snprintf(rbuf, sizeof(rbuf), zh ? "%s (%u區)" : "%s (%u)",
                     rname, (unsigned)rcount);
            lv_label_set_text(s_region_lbls[r], rbuf);
            lv_obj_set_flag(s_region_btns[r], LV_OBJ_FLAG_HIDDEN, false);
        }
        for (uint8_t k = 0; k < PICKER_PER_PAGE; k++) {
            lv_obj_set_flag(s_dist_grid_btns[k], LV_OBJ_FLAG_HIDDEN, true);
        }
        lv_obj_set_flag(s_page_row, LV_OBJ_FLAG_HIDDEN, true);
        return;
    }

    /* PICK_DISTRICT: 2x2 zero-scroll grid (max 4 per page). */
    const uint8_t active_idx = hk_weather_config_get_district();
    uint8_t indices[HK_WEATHER_DISTRICT_COUNT];
    uint8_t total = hk_weather_db_region_districts(s_picker_region, indices,
                                                   HK_WEATHER_DISTRICT_COUNT);
    uint8_t total_pages = (total == 0) ? 1u : (uint8_t)((total + PICKER_PER_PAGE - 1u) / PICKER_PER_PAGE);
    if (s_picker_page >= total_pages) {
        s_picker_page = (uint8_t)(total_pages - 1u);
    }

    lv_label_set_text(s_pick_title_lbl, hk_weather_db_region_name(s_picker_region, zh));
    for (int r = 0; r < HK_REGION_COUNT; r++) {
        lv_obj_set_flag(s_region_btns[r], LV_OBJ_FLAG_HIDDEN, true);
    }

    uint8_t start = (uint8_t)(s_picker_page * PICKER_PER_PAGE);
    for (uint8_t slot = 0; slot < PICKER_PER_PAGE; slot++) {
        uint8_t pos = (uint8_t)(start + slot);
        if (pos < total) {
            uint8_t d_idx = indices[pos];
            const hk_weather_district_info_t *info = hk_weather_db_district(d_idx);
            s_dist_slot_idx[slot] = d_idx;
            lv_label_set_text(s_dist_grid_lbls[slot],
                              info ? (zh ? info->name_zh : info->name_en) : "--");
            bool is_active = (d_idx == active_idx);
            lv_obj_set_style_bg_color(s_dist_grid_btns[slot],
                                      lv_color_hex(is_active ? COL_TEAL : COL_CARD), 0);
            lv_obj_set_style_border_color(s_dist_grid_btns[slot],
                                          lv_color_hex(is_active ? COL_TEAL_BORDER : COL_CARD_BORDER),
                                          0);
            lv_obj_set_flag(s_dist_grid_btns[slot], LV_OBJ_FLAG_HIDDEN, false);
        } else {
            s_dist_slot_idx[slot] = HK_WEATHER_DISTRICT_COUNT;
            lv_obj_set_flag(s_dist_grid_btns[slot], LV_OBJ_FLAG_HIDDEN, true);
        }
    }

    if (total_pages > 1u) {
        char pbuf[24];
        snprintf(pbuf, sizeof(pbuf), "%u/%u",
                 (unsigned)(s_picker_page + 1u), (unsigned)total_pages);
        lv_label_set_text(s_prev_lbl, zh ? LV_SYMBOL_LEFT " 上頁" : LV_SYMBOL_LEFT " Prev");
        lv_label_set_text(s_next_lbl, zh ? "下頁 " LV_SYMBOL_RIGHT : "Next " LV_SYMBOL_RIGHT);
        lv_label_set_text(s_page_lbl, pbuf);
        lv_obj_set_style_text_color(s_prev_lbl,
                                    lv_color_hex(s_picker_page > 0 ? COL_TEXT : COL_DIM), 0);
        lv_obj_set_style_text_color(s_next_lbl,
                                    lv_color_hex((s_picker_page + 1u < total_pages) ? COL_TEXT : COL_DIM),
                                    0);
        lv_obj_set_flag(s_page_row, LV_OBJ_FLAG_HIDDEN, false);
    } else {
        lv_obj_set_flag(s_page_row, LV_OBJ_FLAG_HIDDEN, true);
    }
}

static void on_dist_open_clicked(lv_event_t *e)
{
    (void)e;
    s_picker_step = PICK_REGION;
    render_picker();
}

static void on_sunset_clicked(lv_event_t *e)
{
    (void)e;
    s_show_srs_detail = !s_show_srs_detail;
    render_main();
}

static void on_speak_clicked(lv_event_t *e)
{
    (void)e;
    if (!hk_weather_net_request_speak(-1)) {
        s_hint_kind = HINT_VOICE_BUSY;
        s_hint_until_ms = ui_now_ms() + STATUS_HINT_MS;
        render_main();
    }
}

static void on_refresh_clicked(lv_event_t *e)
{
    (void)e;
    if (s_ui_snap && s_ui_snap->refreshing) {
        return;
    }
    if (hk_weather_net_request_refresh(true)) {
        s_last_manual_req_ms = ui_now_ms();
        s_hint_kind = HINT_NONE;
        s_hint_until_ms = 0;
        atomic_store(&s_dirty, true);
        render_main();
    } else {
        s_hint_kind = HINT_COOLDOWN;
        s_hint_until_ms = ui_now_ms() + STATUS_HINT_MS;
        render_main();
    }
}

static void on_picker_back_clicked(lv_event_t *e)
{
    (void)e;
    if (s_picker_step == PICK_DISTRICT) {
        s_picker_step = PICK_REGION;
    } else {
        s_picker_step = PICK_CLOSED;
    }
    render_picker();
}

static void on_region_clicked(lv_event_t *e)
{
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    if (r < 0 || r >= HK_REGION_COUNT) {
        return;
    }
    s_picker_region = (hk_weather_region_t)r;
    s_picker_page = 0;

    /* Start on the page holding the current district when opening its region. */
    uint8_t active_idx = hk_weather_config_get_district();
    uint8_t indices[HK_WEATHER_DISTRICT_COUNT];
    uint8_t total = hk_weather_db_region_districts(s_picker_region, indices,
                                                   HK_WEATHER_DISTRICT_COUNT);
    for (uint8_t i = 0; i < total; i++) {
        if (indices[i] == active_idx) {
            s_picker_page = (uint8_t)(i / PICKER_PER_PAGE);
            break;
        }
    }

    s_picker_step = PICK_DISTRICT;
    render_picker();
}

static void on_district_pick_clicked(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (slot < 0 || slot >= (int)PICKER_PER_PAGE) {
        return;
    }
    uint8_t idx = s_dist_slot_idx[slot];
    if (idx >= HK_WEATHER_DISTRICT_COUNT) {
        return;
    }
    (void)hk_weather_config_set_district(idx);
    s_picker_step = PICK_CLOSED;
    render_picker();
}

static void on_page_clicked(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t indices[HK_WEATHER_DISTRICT_COUNT];
    uint8_t total = hk_weather_db_region_districts(s_picker_region, indices,
                                                   HK_WEATHER_DISTRICT_COUNT);
    uint8_t total_pages = (total == 0) ? 1u : (uint8_t)((total + PICKER_PER_PAGE - 1u) / PICKER_PER_PAGE);
    int next = (int)s_picker_page + delta;
    if (next >= 0 && next < (int)total_pages) {
        s_picker_page = (uint8_t)next;
        render_picker();
    }
}

static void ui_poll_timer_cb(lv_timer_t *t)
{
    if (!atomic_load(&s_visible)) {
        lv_timer_pause(t);
        return;
    }
    bool dirty = atomic_exchange(&s_dirty, false);
    int64_t now = ui_now_ms();
    bool hint_expired = (s_hint_until_ms > 0) && (now >= s_hint_until_ms);
    if (hint_expired) {
        s_hint_until_ms = 0;
        s_hint_kind = HINT_NONE;
    }
    bool cooldown_expired = (s_last_manual_req_ms > 0) &&
                            ((now - s_last_manual_req_ms) >= MANUAL_COOLDOWN_MS);
    if (cooldown_expired) {
        s_last_manual_req_ms = 0;
    }
    bool tick_due = (s_last_tick_ms == 0) || ((now - s_last_tick_ms) >= COUNTDOWN_TICK_MS);
    if (!dirty && !tick_due && !hint_expired && !cooldown_expired) {
        return;
    }
    if (tick_due) {
        s_last_tick_ms = now;
    }
    if (s_picker_step == PICK_CLOSED) {
        render_main();
    } else if (dirty) {
        render_picker();
    }
}

void hk_weather_ui_mark_dirty(void)
{
    atomic_store(&s_dirty, true);
}

void hk_weather_ui_set_visible(bool visible)
{
    bool prev = atomic_exchange(&s_visible, visible);
    if (visible == prev) {
        return;
    }
    if (visible) {
        s_last_tick_ms = ui_now_ms();
        atomic_store(&s_dirty, false);
        if (s_poll_timer) {
            lv_timer_resume(s_poll_timer);
        }
        if (s_picker_step == PICK_CLOSED) {
            if (s_picker) {
                lv_obj_set_flag(s_picker, LV_OBJ_FLAG_HIDDEN, true);
            }
            if (s_main) {
                lv_obj_set_flag(s_main, LV_OBJ_FLAG_HIDDEN, false);
            }
            render_main();
        } else {
            render_picker();
        }
        (void)hk_weather_net_request_refresh(false);
    } else {
        if (s_poll_timer) {
            lv_timer_pause(s_poll_timer);
        }
        s_hint_until_ms = 0;
        s_hint_kind = HINT_NONE;
        if (s_picker_step != PICK_CLOSED) {
            s_picker_step = PICK_CLOSED;
            if (s_picker) {
                lv_obj_set_flag(s_picker, LV_OBJ_FLAG_HIDDEN, true);
            }
            if (s_main) {
                lv_obj_set_flag(s_main, LV_OBJ_FLAG_HIDDEN, false);
            }
        }
    }
}

bool hk_weather_ui_in_subpage(void)
{
    return s_picker_step != PICK_CLOSED;
}

void hk_weather_ui_build(lv_obj_t *tile)
{
    if (!tile) {
        return;
    }
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flag(tile, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_style_bg_color(tile, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);

    if (!s_ui_snap) {
        s_ui_snap = (hk_weather_snapshot_t *)heap_caps_calloc(
            1, sizeof(*s_ui_snap), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_ui_snap) {
            ESP_LOGE(TAG, "PSRAM alloc failed for weather UI snapshot");
        }
    }

    /* Main panoramic screen (circular safe frame y in [34, 412]). */
    s_main = lv_obj_create(tile);
    lv_obj_set_size(s_main, lv_pct(100), lv_pct(100));
    style_clear_box(s_main);

    /* 1. Top centered district button (216 x 38, y = 34) */
    lv_obj_t *dist_btn = make_btn(s_main, 216, 38, 19, COL_BTN, COL_TEAL_BORDER,
                                  on_dist_open_clicked, NULL, ui_font16(), &s_dist_lbl);
    lv_obj_align(dist_btn, LV_ALIGN_TOP_MID, 0, 34);
    lv_obj_set_width(s_dist_lbl, 196);
    lv_obj_set_height(s_dist_lbl, lv_font_get_line_height(ui_font16()));
    lv_label_set_long_mode(s_dist_lbl, LV_LABEL_LONG_MODE_DOTS);

    /* 2. Warning ribbon (290 x 26, y = 78, hidden when warning_count == 0) */
    s_warn_pill = lv_obj_create(s_main);
    lv_obj_set_size(s_warn_pill, 290, 26);
    lv_obj_align(s_warn_pill, LV_ALIGN_TOP_MID, 0, 78);
    lv_obj_set_style_bg_color(s_warn_pill, lv_color_hex(COL_WARN_AMBER), 0);
    lv_obj_set_style_bg_opa(s_warn_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_warn_pill, 13, 0);
    lv_obj_set_style_border_width(s_warn_pill, 0, 0);
    lv_obj_set_style_pad_all(s_warn_pill, 0, 0);
    lv_obj_set_flag(s_warn_pill, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_flag(s_warn_pill, LV_OBJ_FLAG_HIDDEN, true);

    s_warn_lbl = lv_label_create(s_warn_pill);
    lv_obj_set_width(s_warn_lbl, 270);
    lv_obj_set_height(s_warn_lbl, lv_font_get_line_height(ui_font14()));
    lv_label_set_long_mode(s_warn_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_warn_lbl, ui_font14(), 0);
    lv_obj_set_style_text_color(s_warn_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(s_warn_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_warn_lbl);

    /* 3. Hero block (348 x 82, y = 112) */
    lv_obj_t *hero = lv_obj_create(s_main);
    lv_obj_set_size(hero, 348, 82);
    lv_obj_align(hero, LV_ALIGN_TOP_MID, 0, 112);
    lv_obj_set_style_bg_color(hero, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(hero, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(hero, 18, 0);
    lv_obj_set_style_border_width(hero, 1, 0);
    lv_obj_set_style_border_color(hero, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_pad_all(hero, 0, 0);
    lv_obj_set_flag(hero, LV_OBJ_FLAG_SCROLLABLE, false);

    s_temp_lbl = lv_label_create(hero);
    lv_obj_set_width(s_temp_lbl, 96);
    lv_obj_set_style_text_font(s_temp_lbl, ui_font28(), 0);
    lv_obj_set_style_text_color(s_temp_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_align(s_temp_lbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(s_temp_lbl, LV_ALIGN_LEFT_MID, 14, 0);

    s_cond_lbl = lv_label_create(hero);
    lv_obj_set_width(s_cond_lbl, 222);
    lv_obj_set_height(s_cond_lbl, lv_font_get_line_height(ui_font16()));
    lv_label_set_long_mode(s_cond_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_cond_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_cond_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_pos(s_cond_lbl, 114, 10);

    s_rain_uv_lbl = lv_label_create(hero);
    lv_obj_set_width(s_rain_uv_lbl, 222);
    lv_obj_set_height(s_rain_uv_lbl, lv_font_get_line_height(ui_font14()));
    lv_label_set_long_mode(s_rain_uv_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_rain_uv_lbl, ui_font14(), 0);
    lv_obj_set_style_text_color(s_rain_uv_lbl, lv_color_hex(COL_DIM_LIGHT), 0);
    lv_obj_set_pos(s_rain_uv_lbl, 114, 33);

    s_fresh_lbl = lv_label_create(hero);
    lv_obj_set_width(s_fresh_lbl, 222);
    lv_obj_set_height(s_fresh_lbl, lv_font_get_line_height(ui_font14()));
    lv_label_set_long_mode(s_fresh_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_fresh_lbl, ui_font14(), 0);
    lv_obj_set_style_text_color(s_fresh_lbl, lv_color_hex(COL_DIM), 0);
    lv_obj_set_pos(s_fresh_lbl, 114, 54);

    /* 4. Tappable Sunset Golden Hour card (348 x 46, y = 200) */
    s_sunset_card = lv_button_create(s_main);
    lv_obj_set_size(s_sunset_card, 348, 46);
    lv_obj_align(s_sunset_card, LV_ALIGN_TOP_MID, 0, 200);
    lv_obj_set_style_bg_color(s_sunset_card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(s_sunset_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_sunset_card, 16, 0);
    lv_obj_set_style_border_width(s_sunset_card, 1, 0);
    lv_obj_set_style_border_color(s_sunset_card, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_pad_all(s_sunset_card, 4, 0);
    lv_obj_set_style_shadow_width(s_sunset_card, 0, 0);
    lv_obj_add_event_cb(s_sunset_card, on_sunset_clicked, LV_EVENT_CLICKED, NULL);

    s_sunset_lbl = lv_label_create(s_sunset_card);
    lv_obj_set_width(s_sunset_lbl, 324);
    lv_obj_set_height(s_sunset_lbl, lv_font_get_line_height(ui_font14()));
    lv_label_set_long_mode(s_sunset_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_sunset_lbl, ui_font14(), 0);
    lv_obj_set_style_text_color(s_sunset_lbl, lv_color_hex(COL_DIM), 0);
    lv_obj_set_style_text_align(s_sunset_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_sunset_lbl);

    /* 5. 3-day forecast row (352 x 76, y = 256, three 112 x 76 cards, 8 px gap) */
    lv_obj_t *fc_row = lv_obj_create(s_main);
    lv_obj_set_size(fc_row, 352, 76);
    lv_obj_align(fc_row, LV_ALIGN_TOP_MID, 0, 256);
    style_clear_box(fc_row);
    lv_obj_set_flex_flow(fc_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(fc_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(fc_row, 8, 0);

    for (int i = 0; i < HK_WEATHER_FORECAST_DAYS; i++) {
        fc_card_ui_t *c = &s_fc_cards[i];
        c->card = lv_obj_create(fc_row);
        lv_obj_set_size(c->card, 112, 76);
        lv_obj_set_style_bg_color(c->card, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_opa(c->card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c->card, 16, 0);
        lv_obj_set_style_border_width(c->card, 1, 0);
        lv_obj_set_style_border_color(c->card, lv_color_hex(COL_CARD_BORDER), 0);
        lv_obj_set_style_pad_all(c->card, 0, 0);
        lv_obj_set_flag(c->card, LV_OBJ_FLAG_SCROLLABLE, false);

        c->week_lbl = lv_label_create(c->card);
        lv_obj_set_style_text_font(c->week_lbl, ui_font14(), 0);
        lv_obj_set_style_text_color(c->week_lbl, lv_color_hex(COL_DIM), 0);
        lv_obj_align(c->week_lbl, LV_ALIGN_TOP_MID, 0, 6);

        lv_obj_t *mid = lv_obj_create(c->card);
        lv_obj_set_size(mid, 104, 22);
        lv_obj_align(mid, LV_ALIGN_CENTER, 0, 0);
        style_clear_box(mid);
        lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(mid, 4, 0);

        c->psr_dot = lv_obj_create(mid);
        lv_obj_set_size(c->psr_dot, 8, 8);
        lv_obj_set_style_radius(c->psr_dot, 4, 0);
        lv_obj_set_style_border_width(c->psr_dot, 0, 0);
        lv_obj_set_style_bg_color(c->psr_dot, lv_color_hex(0x30363D), 0);
        lv_obj_set_style_bg_opa(c->psr_dot, LV_OPA_COVER, 0);
        lv_obj_set_flag(c->psr_dot, LV_OBJ_FLAG_SCROLLABLE, false);

        c->cond_lbl = lv_label_create(mid);
        lv_obj_set_style_max_width(c->cond_lbl, 86, 0);
        lv_obj_set_height(c->cond_lbl, lv_font_get_line_height(ui_font14()));
        lv_label_set_long_mode(c->cond_lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(c->cond_lbl, ui_font14(), 0);
        lv_obj_set_style_text_color(c->cond_lbl, lv_color_hex(COL_TEXT), 0);

        c->range_lbl = lv_label_create(c->card);
        lv_obj_set_style_text_font(c->range_lbl, ui_font16(), 0);
        lv_obj_set_style_text_color(c->range_lbl, lv_color_hex(COL_TEXT), 0);
        lv_obj_align(c->range_lbl, LV_ALIGN_BOTTOM_MID, 0, -6);
    }

    /* 6. Bottom action row (y = 346) */
    lv_obj_t *actions = lv_obj_create(s_main);
    lv_obj_set_size(actions, 220, 46);
    lv_obj_align(actions, LV_ALIGN_TOP_MID, 0, 346);
    style_clear_box(actions);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(actions, 10, 0);

    make_btn(actions, 164, 46, 23, COL_ACCENT, 0,
             on_speak_clicked, NULL, ui_font16(), &s_speak_lbl);
    make_btn(actions, 46, 46, 23, COL_BTN, COL_CARD_BORDER,
             on_refresh_clicked, NULL, ui_font16(), &s_refresh_lbl);

    /* 2-step zero-scroll 18-district picker overlay (hidden by default) */
    s_picker = lv_obj_create(tile);
    lv_obj_set_size(s_picker, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_picker, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_picker, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_picker, 0, 0);
    lv_obj_set_style_pad_all(s_picker, 0, 0);
    lv_obj_set_scrollbar_mode(s_picker, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flag(s_picker, LV_OBJ_FLAG_SCROLLABLE, false);
    lv_obj_set_flag(s_picker, LV_OBJ_FLAG_HIDDEN, true);

    lv_obj_t *back_lbl = NULL;
    lv_obj_t *back_btn = make_btn(s_picker, 52, 40, 20, COL_BTN, COL_CARD_BORDER,
                                  on_picker_back_clicked, NULL, ui_font16(), &back_lbl);
    lv_obj_align(back_btn, LV_ALIGN_TOP_MID, -94, 44);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);

    s_pick_title_lbl = lv_label_create(s_picker);
    lv_obj_set_width(s_pick_title_lbl, 176);
    lv_obj_set_height(s_pick_title_lbl, lv_font_get_line_height(ui_font20()));
    lv_label_set_long_mode(s_pick_title_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_pick_title_lbl, ui_font20(), 0);
    lv_obj_set_style_text_color(s_pick_title_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_align(s_pick_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_pick_title_lbl, LV_ALIGN_TOP_MID, 28, 52);

    /* Step 1: 3 wide region buttons (280 x 54) */
    for (int r = 0; r < HK_REGION_COUNT; r++) {
        s_region_btns[r] = make_btn(s_picker, 280, 54, 16, COL_CARD, COL_CARD_BORDER,
                                    on_region_clicked, (void *)(intptr_t)r,
                                    ui_font20(), &s_region_lbls[r]);
        lv_obj_align(s_region_btns[r], LV_ALIGN_TOP_MID, 0, 128 + r * 68);
    }

    /* Step 2: 2x2 district grid (156 x 62, 12 px gaps) */
    for (uint8_t slot = 0; slot < PICKER_PER_PAGE; slot++) {
        int col = (int)(slot % 2u);
        int row = (int)(slot / 2u);
        int32_t x_ofs = (col == 0) ? -84 : 84;
        int32_t y_ofs = 124 + row * 74;
        s_dist_grid_btns[slot] = make_btn(s_picker, 156, 62, 16, COL_CARD, COL_CARD_BORDER,
                                          on_district_pick_clicked, (void *)(intptr_t)slot,
                                          ui_font16(), &s_dist_grid_lbls[slot]);
        lv_obj_align(s_dist_grid_btns[slot], LV_ALIGN_TOP_MID, x_ofs, y_ofs);
        lv_obj_set_width(s_dist_grid_lbls[slot], 144);
        lv_label_set_long_mode(s_dist_grid_lbls[slot], LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_flag(s_dist_grid_btns[slot], LV_OBJ_FLAG_HIDDEN, true);
    }

    /* Step 2 pagination row (shown only when total_pages > 1) */
    s_page_row = lv_obj_create(s_picker);
    lv_obj_set_size(s_page_row, 276, 42);
    lv_obj_align(s_page_row, LV_ALIGN_TOP_MID, 0, 292);
    style_clear_box(s_page_row);
    lv_obj_set_flex_flow(s_page_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_page_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_page_row, 10, 0);
    lv_obj_set_flag(s_page_row, LV_OBJ_FLAG_HIDDEN, true);

    (void)make_btn(s_page_row, 96, 42, 21, COL_BTN, COL_CARD_BORDER,
                   on_page_clicked, (void *)(intptr_t)-1, ui_font14(), &s_prev_lbl);
    s_page_lbl = lv_label_create(s_page_row);
    lv_obj_set_width(s_page_lbl, 64);
    lv_obj_set_style_text_font(s_page_lbl, ui_font16(), 0);
    lv_obj_set_style_text_color(s_page_lbl, lv_color_hex(COL_DIM_LIGHT), 0);
    lv_obj_set_style_text_align(s_page_lbl, LV_TEXT_ALIGN_CENTER, 0);
    (void)make_btn(s_page_row, 96, 42, 21, COL_BTN, COL_CARD_BORDER,
                   on_page_clicked, (void *)(intptr_t)1, ui_font14(), &s_next_lbl);

    render_main();

    if (!s_poll_timer) {
        s_poll_timer = lv_timer_create(ui_poll_timer_cb, UI_POLL_MS, NULL);
    }
    if (s_poll_timer) {
        if (atomic_load(&s_visible)) {
            lv_timer_resume(s_poll_timer);
        } else {
            lv_timer_pause(s_poll_timer);
        }
    }
    ESP_LOGI(TAG, "HK Weather 466x466 round AMOLED UI built");
}

#else /* CONFIG_MUSE_UI_FREEINK */

void hk_weather_ui_set_visible(bool visible)
{
    (void)visible;
}

bool hk_weather_ui_in_subpage(void)
{
    return false;
}

void hk_weather_ui_mark_dirty(void)
{
}

#endif /* !CONFIG_MUSE_UI_FREEINK */
