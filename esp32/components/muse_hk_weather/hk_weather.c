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

#include "hk_weather.h"
#include "hk_weather_config.h"
#include "hk_weather_console.h"
#include "hk_weather_net.h"
#include "hk_weather_ui.h"

#include "esp_log.h"
#include "sdkconfig.h"

#include "muse_ble.h"
#include "muse_chat.h"
#if !CONFIG_MUSE_UI_FREEINK
#include "muse_ui.h"
#endif

static const char *TAG = "hk_weather";

static void on_cfg_changed(void)
{
    hk_weather_ui_mark_dirty();
}

static void on_console_refresh(void)
{
    (void)hk_weather_net_request_refresh(true);
}

static void on_console_goto(void)
{
#if !CONFIG_MUSE_UI_FREEINK
    (void)muse_ui_run_in_lvgl(muse_ui_goto, "weather");
#endif
}

static const hk_weather_console_ops_t s_console_ops = {
    .on_refresh = on_console_refresh,
    .on_speak = hk_weather_net_request_speak,
    .on_goto_screen = on_console_goto,
    .get_snapshot = hk_weather_net_get_snapshot,
};

#if !CONFIG_MUSE_UI_FREEINK
static const muse_weather_ui_ops_t s_ui_ops = {
    .build = hk_weather_ui_build,
    .set_visible = hk_weather_ui_set_visible,
    .in_subpage = hk_weather_ui_in_subpage,
};
#endif

void hk_weather_init(void)
{
    esp_err_t err = hk_weather_config_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "hk_weather_config_init returned %d; continuing with defaults", (int)err);
    }
    hk_weather_config_set_change_cb(on_cfg_changed);

    err = hk_weather_net_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "hk_weather_net_init returned %d", (int)err);
    }
    hk_weather_net_set_dirty_cb(hk_weather_ui_mark_dirty);

#if CONFIG_MUSE_VOICE_SESSION
    hk_weather_net_set_speak_cb(muse_chat_speak_local);
    (void)muse_chat_add_local_query_hook(hk_weather_net_handle_voice_query);
#endif

    hk_weather_console_set_ops(&s_console_ops);
    (void)muse_ble_add_wired_cmd_hook(hk_weather_console_command);

#if !CONFIG_MUSE_UI_FREEINK
    muse_ui_set_weather_ops(&s_ui_ops);
#endif
}
