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

#ifdef __cplusplus
extern "C" {
#endif

#define HK_STT_SAMPLE_RATE      16000
#define HK_STT_MAX_SECONDS      15
#define HK_STT_MAX_PCM_BYTES    (HK_STT_SAMPLE_RATE * 2 * HK_STT_MAX_SECONDS)
#define HK_STT_WAV_HEADER_BYTES 44

/* Writes a 44-byte RIFF/WAVE header for mono 16-bit little-endian PCM. */
void hk_stt_write_wav_header(uint8_t hdr[HK_STT_WAV_HEADER_BYTES],
                             uint32_t pcm_bytes,
                             uint32_t sample_rate);

/* Returns the exact encoded Base64 byte length for `raw_len` input bytes
 * (0 on `raw_len == 0` or size_t overflow). */
size_t hk_stt_base64_len(size_t raw_len);

/* Encodes `len` bytes of `in` as standard RFC 4648 Base64 into `out`.
 * Requires `out_cap >= hk_stt_base64_len(len)`; writes a trailing NUL when
 * `out_cap` has room. Returns encoded byte count, or 0 on error/empty input. */
size_t hk_stt_base64_encode(const uint8_t *in, size_t len, char *out, size_t out_cap);

/* Extracts candidates[0].content.parts text parts (skipping thought parts),
 * trims leading/trailing ASCII whitespace, and writes NUL-terminated UTF-8
 * into `out`. Returns false on error, blocked/empty/non-string text,
 * malformed JSON, or overflow. */
bool hk_stt_parse_gemini_response(const char *json, char *out, size_t cap);

/* Builds Gemini generateContent URL:
 * https://generativelanguage.googleapis.com/v1beta/models/<model>:generateContent
 * Validates `model` strictly against [A-Za-z0-9._-] (len 1..HK_MODEL_MAX),
 * rejecting "..", leading '.', path/query characters, and truncation. */
bool hk_stt_build_gemini_url(const char *model, char *out, size_t cap);

/* Returns true when `url` targets an OpenAI-compatible Chat Completions
 * endpoint (contains "/chat/completions", case-insensitive) such as Strata,
 * LM Studio, or Ollama multimodal audio servers. */
bool hk_stt_url_is_chat_completions(const char *url);

/* Parses an OpenAI-compatible STT response from either:
 *   - /v1/audio/transcriptions: {"text": "..."}
 *   - /v1/chat/completions:     {"choices":[{"message":{"content":"..."}}]}
 * Strips any leading <think>...</think> reasoning block and trims ASCII
 * whitespace. Returns false on error/empty/overflow. */
bool hk_stt_parse_openai_response(const char *json, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
