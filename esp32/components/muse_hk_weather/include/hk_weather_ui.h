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

#pragma once

#include <stdbool.h>

#include "sdkconfig.h"
#if !CONFIG_MUSE_UI_FREEINK
#include "lvgl.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if !CONFIG_MUSE_UI_FREEINK
/* Build the 466x466 round AMOLED panoramic weather & sunset radar UI on tile. */
void hk_weather_ui_build(lv_obj_t *tile);
#endif

/* Notify the weather UI that its tile entered or left the active screen. */
void hk_weather_ui_set_visible(bool visible);

/* True while the 2-step 18-district picker overlay is open (locks tile swipe). */
bool hk_weather_ui_in_subpage(void);

/* Request a weather UI redraw on the next active LVGL timer tick (any task). */
void hk_weather_ui_mark_dirty(void);

#ifdef __cplusplus
}
#endif
