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

#include "hk_voice_config.h"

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

/* Resolves the effective model / voice for `mode`, falling back to that
 * engine's default when NVS still holds a model or preset voice left over
 * from another TTS engine (while preserving valid custom IDs). */
const char *hk_tts_resolve_model(hk_tts_mode_t mode, const char *model);
const char *hk_tts_resolve_voice(hk_tts_mode_t mode, const char *voice);

/* Builds Google Gemini standard TTS generateContent JSON body with
 * responseModalities:["AUDIO"], prebuiltVoiceConfig.voiceName, and natural
 * Hong Kong Cantonese style/speed/tone prompt guidance.
 * Free the returned buffer with cJSON_free(). */
char *hk_tts_build_gemini_body_ex(const char *text, const char *voice_name,
                                  uint8_t speed_pct, const char *tone);

/* Convenience wrapper calling hk_tts_build_gemini_body_ex(..., 100, "neutral"). */
char *hk_tts_build_gemini_body(const char *text, const char *voice_name);

/* Writes a 44-byte streaming RIFF/WAVE header (16-bit LE PCM, data size
 * 0xFFFFFFFF) so muse_chat_session's decode() resamples and plays PCM
 * seamlessly across multi-sentence chunks. */
void hk_tts_write_stream_wav_header(uint8_t hdr[44], uint32_t sample_rate, uint16_t channels);

/* Zero-heap, split-read-safe streaming JSON base64-to-PCM decoder for Google
 * Gemini TTS generateContent responses ("data": "<base64 24kHz PCM>"). */
typedef struct {
    uint8_t state;
    uint8_t match_pos;
    uint32_t b64_acc;
    uint8_t b64_count;
    bool escaped;
    uint8_t err_match_pos;
    uint8_t err_state;
    bool api_error;
} hk_gemini_audio_t;

void hk_tts_gemini_audio_init(hk_gemini_audio_t *st);

/* Feeds `in_len` bytes of Gemini JSON into the decoder, writing raw PCM bytes
 * into `out` (never exceeding `out_cap`). Returns the exact byte count written. */
size_t hk_tts_gemini_audio_feed(hk_gemini_audio_t *st,
                                const uint8_t *in, size_t in_len,
                                uint8_t *out, size_t out_cap);

/* Streaming RIFF/WAVE header stripper for chunk >= 1 of multi-sentence WAV
 * responses (e.g. Local AI TTS). Passes non-RIFF streams through untouched. */
typedef struct {
    uint8_t state;      /* 0=probe, 1=scan chunks, 2=skip subchunk, 3=passthrough */
    uint8_t buf[12];
    uint8_t buf_len;
    size_t skip_rem;
} hk_wav_strip_t;

void hk_tts_wav_strip_init(hk_wav_strip_t *st);

/* Feeds `in_len` bytes, copying post-header payload bytes (or full non-WAV
 * stream) into `out` (up to `out_cap`). Returns bytes written to `out`. */
size_t hk_tts_wav_strip_feed(hk_wav_strip_t *st,
                             const uint8_t *in, size_t in_len,
                             uint8_t *out, size_t out_cap);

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

/* Builds MiniMax Global t2a_v2 streaming JSON body with language_boost
 * "Chinese,Yue", text_normalization_mode "basic", built-in Hong Kong
 * Cantonese/English pronunciation_dict rules, hex MP3 output
 * (32 kHz / 64 kbps mono), speed_pct / 100.0, pitch clamped to [-12, 12],
 * legacy full-width host voice_id normalization, and tone mapped to MiniMax
 * emotion. Free the returned buffer with cJSON_free(). */
char *hk_tts_build_minimax_body_ex(const char *text, const char *model,
                                   const char *voice_id, uint8_t speed_pct,
                                   int8_t pitch_pct, const char *tone);

/* Zero-heap, split-read-safe streaming SSE hex-to-MP3 decoder for MiniMax
 * t2a_v2 responses (works for both SSE data: {...} lines and plain JSON).
 * Also captures non-zero base_resp.status_code and status_msg for logging. */
typedef struct {
    uint8_t state;
    uint8_t match_pos;
    uint8_t hi_nibble;
    bool has_hi;
    bool escaped;
    uint8_t err_match_pos;
    uint8_t err_state;
    bool api_error;
    bool code_neg;
    int32_t code_acc;
    int32_t status_code;
    uint8_t msg_state;
    uint8_t msg_match_pos;
    uint8_t msg_len;
    bool msg_escaped;
    char status_msg[64];
} hk_minimax_sse_t;

void hk_tts_minimax_sse_init(hk_minimax_sse_t *st);

/* Feeds `in_len` bytes into the decoder, writing decoded MP3 bytes into `out`
 * (never exceeding `out_cap`). Returns the exact number of bytes written. */
size_t hk_tts_minimax_sse_feed(hk_minimax_sse_t *st,
                               const uint8_t *in, size_t in_len,
                               uint8_t *out, size_t out_cap);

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
