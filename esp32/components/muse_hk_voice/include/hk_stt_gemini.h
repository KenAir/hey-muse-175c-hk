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

#include "muse_stt.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_STT_RESP_BUF_BYTES  16384
#define HK_STT_B64_CHUNK_BYTES 4096
#define HK_STT_B64_RAW_SLICE   3000
#define HK_STT_TEXT_BUF_BYTES  1024

/* Returns the singleton Gemini Cantonese STT provider for
 * muse_stt_set_provider(). */
const muse_stt_provider_t *hk_stt_get_provider(void);

#ifdef HK_HOST_TEST
/* Synchronous test-transport controls for exercising the real STT state
 * machine on the host without FreeRTOS or esp_http_client. */
void hk_stt_host_reset(void);
uint32_t hk_stt_host_last_gen(void);
size_t hk_stt_host_last_wav_len(void);
unsigned hk_stt_host_dispatch_count(void);
const uint8_t *hk_stt_host_wav_buf(void);
bool hk_stt_host_finish_req(uint32_t gen, const char *json_response);
bool hk_stt_host_fail_req(uint32_t gen);
bool hk_stt_host_publish_text(uint32_t gen, const char *text);
size_t hk_stt_host_text_len(void);
#endif

#ifdef __cplusplus
}
#endif
