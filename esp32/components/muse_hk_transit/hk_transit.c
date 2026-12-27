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
#include "hk_transit_console.h"
#include "hk_transit_net.h"

#include "esp_log.h"
#include "sdkconfig.h"

#include "muse_ble.h"
#include "muse_chat.h"
#if !CONFIG_MUSE_UI_FREEINK
#include "muse_ui.h"
#endif

static const char *TAG = "hk_transit";

static void on_cfg_changed(void)
{
    hk_transit_ui_mark_dirty();
}

static void on_console_goto(void)
{
#if !CONFIG_MUSE_UI_FREEINK
    (void)muse_ui_run_in_lvgl(muse_ui_goto, "transit");
#endif
}

static const hk_transit_console_ops_t s_console_ops = {
    .on_refresh = hk_transit_net_request_refresh,
    .on_speak = hk_transit_net_request_speak,
    .on_goto_screen = on_console_goto,
};

#if !CONFIG_MUSE_UI_FREEINK
static const muse_transit_ui_ops_t s_ui_ops = {
    .build = hk_transit_ui_build,
    .set_visible = hk_transit_ui_set_visible,
    .in_subpage = hk_transit_ui_in_subpage,
};
#endif

void hk_transit_init(void)
{
    esp_err_t err = hk_transit_config_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "hk_transit_config_init returned %d; continuing with defaults", (int)err);
    }
    hk_transit_config_set_change_cb(on_cfg_changed);

    err = hk_transit_net_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "hk_transit_net_init returned %d", (int)err);
    }

#if CONFIG_MUSE_VOICE_SESSION
    hk_transit_net_set_speak_cb(muse_chat_speak_local);
#endif

    hk_transit_console_set_ops(&s_console_ops);
    muse_ble_add_wired_cmd_hook(hk_transit_console_command);

#if !CONFIG_MUSE_UI_FREEINK
    muse_ui_set_transit_ops(&s_ui_ops);
#endif
}
