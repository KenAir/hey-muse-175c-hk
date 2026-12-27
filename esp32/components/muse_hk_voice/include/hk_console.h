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
#include <stddef.h>
#include "hk_voice_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Formats "@voice {...}\n" without ever including stt_key or tts_key values. */
void hk_console_format_status(const hk_voice_cfg_t *cfg, char *buf, size_t cap);

/* Installs the callback invoked by "voice.test" (NULL marks it unavailable). */
void hk_console_set_test_speak_cb(bool (*cb)(void));

/* Overrides status output writer; NULL restores muse_console_write on device. */
void hk_console_set_write_cb(bool (*cb)(const void *buf, size_t n));

/* Wired-USB-only command handler called from muse_ble.c run_command().
 * Returns true if `cmd` was handled (sets *res_out to "ok" or "error: ..."). */
bool hk_console_command(const char *cmd, const char *val, const char **res_out);

#ifdef __cplusplus
}
#endif
