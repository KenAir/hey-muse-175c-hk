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
#include <stdint.h>

#include "muse_tts.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_TTS_RING_BYTES 65536

/* Returns the singleton multi-provider Cantonese TTS provider (Fish Audio,
 * Azure Speech, or OpenAI-compatible Relay) for muse_tts_set_provider(). */
const muse_tts_provider_t *hk_tts_get_provider(void);

/* Registers a non-racing playback hook invoked by hk_tts_test_speak() (for
 * example, Task 5 wiring to muse_chat_session / muse_voice_play_sound so test
 * phrases never collide with the speaker I2S DMA buffer or an active reply). */
void hk_tts_set_test_playback_cb(bool (*cb)(const char *text));

/* Speaks HK_TEST_PHRASE_ZH_HK (or HK_TEST_PHRASE_EN when ui_zh_hk is false)
 * via the installed playback hook when TTS is configured. Returns false if TTS
 * is off/unconfigured, no playback hook is registered, or playback is busy. */
bool hk_tts_test_speak(void);

#ifdef HK_HOST_TEST
/* Synchronous test-transport controls for exercising the real router state
 * machine on the host without FreeRTOS or esp_http_client. */
void hk_tts_host_reset(void);
uint32_t hk_tts_host_last_gen(void);
const char *hk_tts_host_last_text(void);
unsigned hk_tts_host_dispatch_count(void);
bool hk_tts_host_begin_req(uint32_t gen);
size_t hk_tts_host_push_chunk(uint32_t gen, const uint8_t *data, size_t len);
void hk_tts_host_finish_req(uint32_t gen, bool ok);
#endif

#ifdef __cplusplus
}
#endif
