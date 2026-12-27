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

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HK_TTS_MAX_TEXT_BYTES 600

/* Strips Markdown (** / __ / ` / #) and http(s) URLs, collapses ASCII
 * whitespace, and truncates cleanly on a valid UTF-8 codepoint boundary at
 * most min(cap - 1, HK_TTS_MAX_TEXT_BYTES) bytes. */
size_t hk_tts_sanitize_text(const char *in, char *out, size_t cap);

/* Splits sanitized UTF-8 text into speakable chunks of at most `max_bytes`.
 * Skips leading ASCII whitespace, prefers breaking after sentence-ending
 * punctuation once >= 18 bytes accumulate (else first terminator, comma,
 * space, or UTF-8 boundary). Returns the next offset (0 only at end of
 * string); the chunk begins at `text + (ret - *chunk_len_out)`. */
size_t hk_tts_next_sentence(const char *text, size_t offset, size_t max_bytes,
                            size_t *chunk_len_out);

/* Strips a leading ID3v2 header/tag (including syncsafe size and optional
 * footer) across arbitrary read boundaries. Updates `*skip_remaining` and
 * returns the number of bytes to skip from the start of `buf`. */
size_t hk_tts_strip_id3v2(const uint8_t *buf, size_t len, size_t *skip_remaining);

/* Builds Fish Audio JSON body with inline tone tag, latency:"low",
 * temperature, and prosody.speed (`speed_pct / 100.0`).
 * Free the returned buffer with cJSON_free(). */
char *hk_tts_build_fish_body_ex(const char *text, const char *voice_id,
                                uint8_t speed_pct, const char *tone);

/* Convenience wrapper calling hk_tts_build_fish_body_ex(..., 100, "neutral"). */
char *hk_tts_build_fish_body(const char *text, const char *voice_id);

/* Builds Azure SSML XML into `out`, XML-escaping text, validating voice_name
 * contains only [A-Za-z0-9_-], and wrapping with <prosody rate pitch> when
 * speed_pct != 100 or pitch_pct != 0. Returns length or 0 on error. */
size_t hk_tts_build_azure_ssml_ex(const char *text, const char *voice_name,
                                  uint8_t speed_pct, int8_t pitch_pct,
                                  char *out, size_t cap);

/* Convenience wrapper calling hk_tts_build_azure_ssml_ex(..., 100, 0, ...). */
size_t hk_tts_build_azure_ssml(const char *text, const char *voice_name, char *out, size_t cap);

/* Builds OpenAI-compatible JSON body including "speed": speed_pct / 100.0.
 * Free the returned buffer with cJSON_free(). */
char *hk_tts_build_relay_body_ex(const char *text, const char *model, const char *voice,
                                 uint8_t speed_pct);

/* Convenience wrapper calling hk_tts_build_relay_body_ex(..., 100). */
char *hk_tts_build_relay_body(const char *text, const char *model, const char *voice);

/* Lock-free SPSC byte ring buffer using C11 acquire/release atomics.
 * Usable capacity is (cap - 1) bytes when cap >= 2.
 * hk_ring_write() is single-producer only; hk_ring_read() is single-consumer only. */
typedef struct {
    uint8_t *buf;
    size_t cap;
    _Atomic size_t head;
    _Atomic size_t tail;
} hk_ring_t;

void hk_ring_init(hk_ring_t *r, uint8_t *storage, size_t cap);

/* Resets head/tail to 0. Caller MUST ensure both producer and consumer are
 * quiesced (no concurrent hk_ring_write() or hk_ring_read(); hk_tts_router.c
 * enforces this via s_ring_gen). */
void hk_ring_reset(hk_ring_t *r);

size_t hk_ring_write(hk_ring_t *r, const uint8_t *data, size_t len);
size_t hk_ring_read(hk_ring_t *r, uint8_t *out, size_t len);

/* Returns an advisory snapshot of readable bytes. Exact only when quiesced or
 * as a lower bound from the single consumer while the producer may advance. */
size_t hk_ring_avail(const hk_ring_t *r);

#ifdef __cplusplus
}
#endif
