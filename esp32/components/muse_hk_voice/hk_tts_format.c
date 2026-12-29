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

#include "hk_tts_format.h"
#include "hk_voice_presets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#ifndef HK_HOST_TEST
#include "esp_heap_caps.h"
#endif

static void *fmt_alloc(size_t n)
{
#ifndef HK_HOST_TEST
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n);
#endif
}

static void fmt_free(void *p)
{
    if (!p) {
        return;
    }
#ifndef HK_HOST_TEST
    heap_caps_free(p);
#else
    free(p);
#endif
}

static uint8_t clamp_speed_pct(uint8_t speed_pct)
{
    if (speed_pct == 0) {
        return 100;
    }
    if (speed_pct < 70) {
        return 70;
    }
    if (speed_pct > 140) {
        return 140;
    }
    return speed_pct;
}

static int8_t clamp_pitch_pct(int8_t pitch_pct)
{
    if (pitch_pct < -15) {
        return -15;
    }
    if (pitch_pct > 15) {
        return 15;
    }
    return pitch_pct;
}

static bool is_ascii_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

static unsigned char ascii_lower(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (unsigned char)(c + ('a' - 'A'));
    }
    return c;
}

static bool has_prefix_ci(const char *s, const char *prefix)
{
    size_t i = 0;
    while (prefix[i] != '\0') {
        unsigned char c = (unsigned char)s[i];
        if (c == '\0' || ascii_lower(c) != (unsigned char)prefix[i]) {
            return false;
        }
        i++;
    }
    return true;
}

static bool is_cont(unsigned char c)
{
    return (c & 0xC0U) == 0x80U;
}

/* Returns the byte length (1..4) of a valid UTF-8 sequence starting at `p`,
 * or 0 if invalid/truncated. */
static size_t utf8_char_len(const unsigned char *p)
{
    unsigned char b0 = p[0];
    if (b0 < 0x80U) {
        return 1;
    }
    if ((b0 & 0xE0U) == 0xC0U) {
        if (b0 < 0xC2U) {
            return 0; /* overlong */
        }
        return is_cont(p[1]) ? 2 : 0;
    }
    if ((b0 & 0xF0U) == 0xE0U) {
        unsigned char b1 = p[1];
        if (!is_cont(b1) || !is_cont(p[2])) {
            return 0;
        }
        if ((b0 == 0xE0U && b1 < 0xA0U) || (b0 == 0xEDU && b1 >= 0xA0U)) {
            return 0; /* overlong or surrogate */
        }
        return 3;
    }
    if ((b0 & 0xF8U) == 0xF0U) {
        unsigned char b1 = p[1];
        if (!is_cont(b1) || !is_cont(p[2]) || !is_cont(p[3])) {
            return 0;
        }
        if ((b0 == 0xF0U && b1 < 0x90U) || (b0 == 0xF4U && b1 >= 0x90U) || b0 > 0xF4U) {
            return 0; /* overlong or > U+10FFFF */
        }
        return 4;
    }
    return 0;
}

size_t hk_tts_sanitize_text(const char *in, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!in) {
        return 0;
    }

    size_t max_out = cap - 1;
    if (max_out > HK_TTS_MAX_TEXT_BYTES) {
        max_out = HK_TTS_MAX_TEXT_BYTES;
    }

    size_t pos = 0;
    bool pending_space = false;
    const unsigned char *p = (const unsigned char *)in;

    while (*p != '\0') {
        unsigned char c = *p;

        if (is_ascii_space(c)) {
            if (pos > 0) {
                pending_space = true;
            }
            p++;
            continue;
        }

        if (has_prefix_ci((const char *)p, "https://") ||
            has_prefix_ci((const char *)p, "http://")) {
            while (*p != '\0' && !is_ascii_space(*p) && *p < 0x80U &&
                   *p != '<' && *p != '>' && *p != '"' && *p != '\'') {
                p++;
            }
            continue;
        }

        if ((c == '*' && p[1] == '*') || (c == '_' && p[1] == '_')) {
            p += 2;
            continue;
        }

        if (c == '`' || c == '#') {
            p++;
            continue;
        }

        size_t cp_len = utf8_char_len(p);
        if (cp_len == 0) {
            p++;
            continue;
        }

        size_t need = cp_len + (pending_space ? 1U : 0U);
        if (pos + need > max_out) {
            break;
        }

        if (pending_space) {
            out[pos++] = ' ';
            pending_space = false;
        }
        memcpy(out + pos, p, cp_len);
        pos += cp_len;
        p += cp_len;
    }

    while (pos > 0 && out[pos - 1] == ' ') {
        pos--;
    }
    out[pos] = '\0';
    return pos;
}

static uint32_t utf8_decode_cp(const unsigned char *p, size_t len)
{
    if (len == 1) {
        return p[0];
    }
    if (len == 2) {
        return ((uint32_t)(p[0] & 0x1FU) << 6) | (uint32_t)(p[1] & 0x3FU);
    }
    if (len == 3) {
        return ((uint32_t)(p[0] & 0x0FU) << 12) |
               ((uint32_t)(p[1] & 0x3FU) << 6) |
               (uint32_t)(p[2] & 0x3FU);
    }
    return ((uint32_t)(p[0] & 0x07U) << 18) |
           ((uint32_t)(p[1] & 0x3FU) << 12) |
           ((uint32_t)(p[2] & 0x3FU) << 6) |
           (uint32_t)(p[3] & 0x3FU);
}

static bool is_sentence_punct(uint32_t cp, char next_byte)
{
    if (cp == 0x3002U || cp == 0xFF01U || cp == 0xFF1FU || cp == 0xFF1BU ||
        cp == '!' || cp == '?' || cp == ';' || cp == '\n') {
        return true;
    }
    if (cp == '.') {
        /* Avoid splitting inside decimal numbers like "25.5°C". */
        if (next_byte >= '0' && next_byte <= '9') {
            return false;
        }
        return true;
    }
    return false;
}

static bool is_comma_punct(uint32_t cp)
{
    return cp == 0xFF0CU || cp == 0x3001U || cp == ',';
}

size_t hk_tts_next_sentence(const char *text, size_t offset, size_t max_bytes,
                            size_t *chunk_len_out)
{
    if (chunk_len_out) {
        *chunk_len_out = 0;
    }
    if (!text || max_bytes == 0) {
        return 0;
    }

    size_t pos = offset;
    while (text[pos] != '\0' && is_ascii_space((unsigned char)text[pos])) {
        pos++;
    }
    if (text[pos] == '\0') {
        return 0;
    }

    size_t start = pos;
    size_t first_sent_end = 0;
    size_t last_comma_end = 0;
    size_t last_space_end = 0;
    size_t last_cp_end = start;
    size_t chosen_end = 0;

    while (text[pos] != '\0') {
        const unsigned char *p = (const unsigned char *)(text + pos);
        size_t cp_len = utf8_char_len(p);
        if (cp_len == 0) {
            if (last_cp_end == start && (pos - start) >= max_bytes) {
                break;
            }
            pos++;
            continue;
        }
        if ((pos - start) + cp_len > max_bytes) {
            if (last_cp_end == start) {
                last_cp_end = pos + cp_len;
            }
            break;
        }

        uint32_t cp = utf8_decode_cp(p, cp_len);
        size_t after = pos + cp_len;
        last_cp_end = after;

        if (is_sentence_punct(cp, text[after])) {
            if (first_sent_end == 0) {
                first_sent_end = after;
            }
            if ((after - start) >= 18U) {
                chosen_end = after;
                break;
            }
        } else if (is_comma_punct(cp)) {
            last_comma_end = after;
        } else if (cp < 0x80U && is_ascii_space((unsigned char)cp)) {
            last_space_end = after;
        }

        pos = after;
    }

    size_t end = chosen_end;
    if (end == 0) {
        if (text[pos] == '\0') {
            end = pos;
        } else if (first_sent_end != 0) {
            end = first_sent_end;
        } else if (last_comma_end != 0) {
            end = last_comma_end;
        } else if (last_space_end != 0) {
            end = last_space_end;
        } else {
            end = last_cp_end;
        }
    }

    while (end > start && is_ascii_space((unsigned char)text[end - 1])) {
        end--;
    }
    if (end <= start) {
        return 0;
    }
    if (chunk_len_out) {
        *chunk_len_out = end - start;
    }
    return end;
}

size_t hk_tts_strip_id3v2(const uint8_t *buf, size_t len, size_t *skip_remaining)
{
    if (!buf || len == 0 || !skip_remaining) {
        return 0;
    }
    if (*skip_remaining > 0) {
        size_t skip = (len < *skip_remaining) ? len : *skip_remaining;
        *skip_remaining -= skip;
        return skip;
    }
    if (len >= 10U &&
        buf[0] == 'I' && buf[1] == 'D' && buf[2] == '3' &&
        buf[3] < 0xFFU && buf[4] < 0xFFU &&
        ((buf[6] | buf[7] | buf[8] | buf[9]) & 0x80U) == 0U) {
        size_t tag_size = ((size_t)buf[6] << 21) |
                          ((size_t)buf[7] << 14) |
                          ((size_t)buf[8] << 7) |
                          (size_t)buf[9];
        size_t total = 10U + tag_size + ((buf[5] & 0x10U) ? 10U : 0U);
        size_t skip = (len < total) ? len : total;
        *skip_remaining = total - skip;
        return skip;
    }
    return 0;
}

static bool voice_name_valid(const char *s);

static const char *gemini_tone_hint(const char *tone)
{
    if (tone && strcmp(tone, "cheerful") == 0) {
        return "語氣開心活潑";
    }
    if (tone && strcmp(tone, "excited") == 0) {
        return "語氣熱情雀躍";
    }
    if (tone && strcmp(tone, "gentle") == 0) {
        return "語氣溫柔親切";
    }
    if (tone && strcmp(tone, "whisper") == 0) {
        return "輕聲細語";
    }
    return "語氣自然親切";
}

static const char *gemini_speed_hint(uint8_t spd)
{
    if (spd <= 85) {
        return "、語速偏慢清晰";
    }
    if (spd >= 115) {
        return "、語速稍快輕快";
    }
    return "";
}

char *hk_tts_build_gemini_body_ex(const char *text, const char *voice_name,
                                  uint8_t speed_pct, const char *tone)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    uint8_t spd = clamp_speed_pct(speed_pct);
    const char *v = hk_tts_resolve_voice(HK_TTS_GEMINI, voice_name);
    const char *tone_h = gemini_tone_hint(tone);
    const char *spd_h = gemini_speed_hint(spd);

    size_t prompt_cap = strlen(text) + 256U;
    char *prompt = (char *)fmt_alloc(prompt_cap);
    if (!prompt) {
        return NULL;
    }
    int pn = snprintf(prompt, prompt_cap,
                      "請以純正自然嘅香港廣東話（粵語，%s%s）逐字朗讀以下內容，唔好加任何額外開場白或解釋：\n%s",
                      tone_h, spd_h, text);
    if (pn <= 0 || (size_t)pn >= prompt_cap) {
        fmt_free(prompt);
        return NULL;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *contents = cJSON_CreateArray();
    cJSON *content0 = cJSON_CreateObject();
    cJSON *parts = cJSON_CreateArray();
    cJSON *part0 = cJSON_CreateObject();
    cJSON *gen_cfg = cJSON_CreateObject();
    cJSON *modalities = cJSON_CreateArray();
    cJSON *speech_cfg = cJSON_CreateObject();
    cJSON *voice_cfg = cJSON_CreateObject();
    cJSON *prebuilt = cJSON_CreateObject();

    if (!root || !contents || !content0 || !parts || !part0 ||
        !gen_cfg || !modalities || !speech_cfg || !voice_cfg || !prebuilt) {
        cJSON_Delete(prebuilt);
        cJSON_Delete(voice_cfg);
        cJSON_Delete(speech_cfg);
        cJSON_Delete(modalities);
        cJSON_Delete(gen_cfg);
        cJSON_Delete(part0);
        cJSON_Delete(parts);
        cJSON_Delete(content0);
        cJSON_Delete(contents);
        cJSON_Delete(root);
        fmt_free(prompt);
        return NULL;
    }

    cJSON *mod_audio = cJSON_CreateString("AUDIO");
    bool ok = mod_audio != NULL &&
              cJSON_AddStringToObject(part0, "text", prompt) != NULL &&
              cJSON_AddStringToObject(prebuilt, "voiceName", v) != NULL;
    fmt_free(prompt);
    if (!ok) {
        cJSON_Delete(mod_audio);
        cJSON_Delete(prebuilt);
        cJSON_Delete(voice_cfg);
        cJSON_Delete(speech_cfg);
        cJSON_Delete(modalities);
        cJSON_Delete(gen_cfg);
        cJSON_Delete(part0);
        cJSON_Delete(parts);
        cJSON_Delete(content0);
        cJSON_Delete(contents);
        cJSON_Delete(root);
        return NULL;
    }

    cJSON_AddItemToArray(parts, part0);
    cJSON_AddItemToObject(content0, "parts", parts);
    cJSON_AddItemToArray(contents, content0);
    cJSON_AddItemToObject(root, "contents", contents);

    cJSON_AddItemToArray(modalities, mod_audio);
    cJSON_AddItemToObject(gen_cfg, "responseModalities", modalities);
    cJSON_AddItemToObject(voice_cfg, "prebuiltVoiceConfig", prebuilt);
    cJSON_AddItemToObject(speech_cfg, "voiceConfig", voice_cfg);
    cJSON_AddItemToObject(gen_cfg, "speechConfig", speech_cfg);
    cJSON_AddItemToObject(root, "generationConfig", gen_cfg);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}

char *hk_tts_build_gemini_body(const char *text, const char *voice_name)
{
    return hk_tts_build_gemini_body_ex(text, voice_name, 100, "neutral");
}

static void write_le16_tts(uint8_t *dst, uint16_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8) & 0xFFU);
}

static void write_le32_tts(uint8_t *dst, uint32_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8) & 0xFFU);
    dst[2] = (uint8_t)((val >> 16) & 0xFFU);
    dst[3] = (uint8_t)((val >> 24) & 0xFFU);
}

void hk_tts_write_stream_wav_header(uint8_t hdr[44], uint32_t sample_rate, uint16_t channels)
{
    if (!hdr) {
        return;
    }
    if (channels < 1 || channels > 2) {
        channels = 1;
    }
    uint16_t block_align = (uint16_t)(channels * 2U);
    uint32_t byte_rate = sample_rate * (uint32_t)block_align;

    memcpy(hdr + 0, "RIFF", 4);
    write_le32_tts(hdr + 4, 0xFFFFFFFFU);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    write_le32_tts(hdr + 16, 16U);
    write_le16_tts(hdr + 20, 1U);         /* PCM */
    write_le16_tts(hdr + 22, channels);
    write_le32_tts(hdr + 24, sample_rate);
    write_le32_tts(hdr + 28, byte_rate);
    write_le16_tts(hdr + 32, block_align);
    write_le16_tts(hdr + 34, 16U);        /* 16-bit LE */
    memcpy(hdr + 36, "data", 4);
    write_le32_tts(hdr + 40, 0xFFFFFFFFU);
}

enum {
    GA_S_SCAN = 0,
    GA_S_COLON = 1,
    GA_S_QUOTE = 2,
    GA_S_B64 = 3,
};

enum {
    GA_E_SCAN = 0,
    GA_E_COLON = 1,
};

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (int)(c - 'A');
    }
    if (c >= 'a' && c <= 'z') {
        return 26 + (int)(c - 'a');
    }
    if (c >= '0' && c <= '9') {
        return 52 + (int)(c - '0');
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

void hk_tts_gemini_audio_init(hk_gemini_audio_t *st)
{
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
}

size_t hk_tts_gemini_audio_feed(hk_gemini_audio_t *st,
                                const uint8_t *in, size_t in_len,
                                uint8_t *out, size_t out_cap)
{
    if (!st || !in || in_len == 0 || (!out && out_cap > 0)) {
        return 0;
    }

    static const char data_key[] = "\"data\"";
    static const size_t data_key_len = sizeof(data_key) - 1;
    static const char err_key[] = "\"error\"";
    static const size_t err_key_len = sizeof(err_key) - 1;

    size_t written = 0;

    for (size_t i = 0; i < in_len; i++) {
        unsigned char c = in[i];
        bool in_b64 = (st->state == GA_S_B64);

        switch (st->state) {
        case GA_S_SCAN:
            if (c == (unsigned char)data_key[st->match_pos]) {
                st->match_pos++;
                if (st->match_pos == data_key_len) {
                    st->state = GA_S_COLON;
                    st->match_pos = 0;
                }
            } else {
                st->match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case GA_S_COLON:
            if (c == ':') {
                st->state = GA_S_QUOTE;
            } else if (!is_ascii_space(c)) {
                st->state = GA_S_SCAN;
                st->match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case GA_S_QUOTE:
            if (c == '"') {
                st->state = GA_S_B64;
                st->escaped = false;
                st->b64_acc = 0;
                st->b64_count = 0;
            } else if (!is_ascii_space(c)) {
                st->state = GA_S_SCAN;
                st->match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case GA_S_B64:
        default:
            if (st->escaped) {
                st->escaped = false;
            } else if (c == '\\') {
                st->escaped = true;
            } else if (c == '"') {
                st->state = GA_S_SCAN;
                st->match_pos = 0;
                st->b64_acc = 0;
                st->b64_count = 0;
                st->escaped = false;
            } else if (c == '=') {
                if (st->b64_count == 2) {
                    if (written < out_cap) {
                        out[written++] = (uint8_t)((st->b64_acc >> 4) & 0xFFU);
                    }
                    st->b64_acc = 0;
                    st->b64_count = 0;
                } else if (st->b64_count == 3) {
                    if (written < out_cap) {
                        out[written++] = (uint8_t)((st->b64_acc >> 10) & 0xFFU);
                    }
                    if (written < out_cap) {
                        out[written++] = (uint8_t)((st->b64_acc >> 2) & 0xFFU);
                    }
                    st->b64_acc = 0;
                    st->b64_count = 0;
                }
            } else {
                int v = b64_val(c);
                if (v >= 0) {
                    st->b64_acc = (st->b64_acc << 6) | (uint32_t)v;
                    st->b64_count++;
                    if (st->b64_count == 4) {
                        if (written < out_cap) {
                            out[written++] = (uint8_t)((st->b64_acc >> 16) & 0xFFU);
                        }
                        if (written < out_cap) {
                            out[written++] = (uint8_t)((st->b64_acc >> 8) & 0xFFU);
                        }
                        if (written < out_cap) {
                            out[written++] = (uint8_t)(st->b64_acc & 0xFFU);
                        }
                        st->b64_acc = 0;
                        st->b64_count = 0;
                    }
                }
            }
            break;
        }

        if (in_b64 || st->api_error) {
            continue;
        }

        switch (st->err_state) {
        case GA_E_SCAN:
            if (c == (unsigned char)err_key[st->err_match_pos]) {
                st->err_match_pos++;
                if (st->err_match_pos == err_key_len) {
                    st->err_state = GA_E_COLON;
                    st->err_match_pos = 0;
                }
            } else {
                st->err_match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case GA_E_COLON:
        default:
            if (c == ':') {
                st->api_error = true;
                st->err_state = GA_E_SCAN;
                st->err_match_pos = 0;
            } else if (!is_ascii_space(c)) {
                st->err_state = GA_E_SCAN;
                st->err_match_pos = (c == '"') ? 1U : 0U;
            }
            break;
        }
    }

    return written;
}

enum {
    WS_PROBE = 0,
    WS_CHUNK_HDR = 1,
    WS_SKIP = 2,
    WS_PASSTHROUGH = 3,
};

void hk_tts_wav_strip_init(hk_wav_strip_t *st)
{
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
}

size_t hk_tts_wav_strip_feed(hk_wav_strip_t *st,
                             const uint8_t *in, size_t in_len,
                             uint8_t *out, size_t out_cap)
{
    if (!st || !in || in_len == 0 || (!out && out_cap > 0)) {
        return 0;
    }
    size_t written = 0;
    size_t i = 0;

    while (i < in_len) {
        if (st->state == WS_PASSTHROUGH) {
            size_t rem = in_len - i;
            size_t avail = out_cap - written;
            size_t copy = rem < avail ? rem : avail;
            if (copy > 0) {
                memcpy(out + written, in + i, copy);
                written += copy;
            }
            break;
        }
        if (st->state == WS_PROBE) {
            st->buf[st->buf_len++] = in[i++];
            bool prefix_ok =
                (st->buf_len == 1 && st->buf[0] == 'R') ||
                (st->buf_len == 2 && st->buf[0] == 'R' && st->buf[1] == 'I') ||
                (st->buf_len == 3 && memcmp(st->buf, "RIF", 3) == 0) ||
                (st->buf_len >= 4 && st->buf_len <= 8 && memcmp(st->buf, "RIFF", 4) == 0) ||
                (st->buf_len == 9 && memcmp(st->buf, "RIFF", 4) == 0 && st->buf[8] == 'W') ||
                (st->buf_len == 10 && memcmp(st->buf, "RIFF", 4) == 0 && memcmp(st->buf + 8, "WA", 2) == 0) ||
                (st->buf_len == 11 && memcmp(st->buf, "RIFF", 4) == 0 && memcmp(st->buf + 8, "WAV", 3) == 0) ||
                (st->buf_len == 12 && memcmp(st->buf, "RIFF", 4) == 0 && memcmp(st->buf + 8, "WAVE", 4) == 0);
            if (!prefix_ok) {
                size_t copy = st->buf_len;
                if (copy > out_cap - written) {
                    copy = out_cap - written;
                }
                if (copy > 0) {
                    memcpy(out + written, st->buf, copy);
                    written += copy;
                }
                st->buf_len = 0;
                st->state = WS_PASSTHROUGH;
            } else if (st->buf_len == 12) {
                st->buf_len = 0;
                st->state = WS_CHUNK_HDR;
            }
        } else if (st->state == WS_CHUNK_HDR) {
            st->buf[st->buf_len++] = in[i++];
            if (st->buf_len == 8) {
                uint32_t csz = (uint32_t)st->buf[4] |
                               ((uint32_t)st->buf[5] << 8) |
                               ((uint32_t)st->buf[6] << 16) |
                               ((uint32_t)st->buf[7] << 24);
                if (memcmp(st->buf, "data", 4) == 0) {
                    st->buf_len = 0;
                    st->state = WS_PASSTHROUGH;
                } else if (csz > 4096U) {
                    st->buf_len = 0;
                    st->state = WS_PASSTHROUGH;
                } else {
                    st->skip_rem = (size_t)csz + ((csz & 1U) ? 1U : 0U);
                    st->buf_len = 0;
                    st->state = (st->skip_rem > 0) ? WS_SKIP : WS_CHUNK_HDR;
                }
            }
        } else if (st->state == WS_SKIP) {
            size_t rem = in_len - i;
            size_t skip = rem < st->skip_rem ? rem : st->skip_rem;
            i += skip;
            st->skip_rem -= skip;
            if (st->skip_rem == 0) {
                st->state = WS_CHUNK_HDR;
            }
        }
    }

    return written;
}

static bool voice_name_valid(const char *s)
{
    if (!s || s[0] == '\0') {
        return false;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'A' && c <= 'Z') ||
                  (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') ||
                  c == '_' || c == '-';
        if (!ok || i >= 96) {
            return false;
        }
    }
    return true;
}

static bool append_bytes(char *out, size_t cap, size_t *pos, const char *src, size_t len)
{
    if (*pos >= cap || len >= cap - *pos) {
        return false;
    }
    if (len > 0) {
        memcpy(out + *pos, src, len);
        *pos += len;
    }
    return true;
}

size_t hk_tts_build_azure_ssml_ex(const char *text, const char *voice_name,
                                  uint8_t speed_pct, int8_t pitch_pct,
                                  char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!text || text[0] == '\0' || !voice_name_valid(voice_name)) {
        return 0;
    }

    uint8_t spd = clamp_speed_pct(speed_pct);
    int8_t pit = clamp_pitch_pct(pitch_pct);
    bool use_prosody = (spd != 100 || pit != 0);

    static const char prefix[] = "<speak version='1.0' xml:lang='zh-HK'><voice name='";
    static const char mid[] = "'>";
    static const char prosody_close[] = "</prosody>";
    static const char suffix[] = "</voice></speak>";

    size_t pos = 0;
    if (!append_bytes(out, cap, &pos, prefix, sizeof(prefix) - 1) ||
        !append_bytes(out, cap, &pos, voice_name, strlen(voice_name)) ||
        !append_bytes(out, cap, &pos, mid, sizeof(mid) - 1)) {
        out[0] = '\0';
        return 0;
    }

    if (use_prosody) {
        char open_tag[64];
        int n = snprintf(open_tag, sizeof(open_tag),
                         "<prosody rate='%+d%%' pitch='%+d%%'>",
                         (int)spd - 100, (int)pit);
        if (n <= 0 || (size_t)n >= sizeof(open_tag) ||
            !append_bytes(out, cap, &pos, open_tag, (size_t)n)) {
            out[0] = '\0';
            return 0;
        }
    }

    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
        unsigned char c = *p;
        const char *rep = NULL;
        size_t rep_len = 0;
        switch (c) {
        case '&':
            rep = "&amp;";
            rep_len = 5;
            break;
        case '<':
            rep = "&lt;";
            rep_len = 4;
            break;
        case '>':
            rep = "&gt;";
            rep_len = 4;
            break;
        case '"':
            rep = "&quot;";
            rep_len = 6;
            break;
        case '\'':
            rep = "&apos;";
            rep_len = 6;
            break;
        default:
            if (c < 0x20U && c != '\t' && c != '\n' && c != '\r') {
                continue;
            }
            rep = (const char *)p;
            rep_len = 1;
            break;
        }
        if (!append_bytes(out, cap, &pos, rep, rep_len)) {
            out[0] = '\0';
            return 0;
        }
    }

    if (use_prosody && !append_bytes(out, cap, &pos, prosody_close, sizeof(prosody_close) - 1)) {
        out[0] = '\0';
        return 0;
    }
    if (!append_bytes(out, cap, &pos, suffix, sizeof(suffix) - 1)) {
        out[0] = '\0';
        return 0;
    }
    out[pos] = '\0';
    return pos;
}

size_t hk_tts_build_azure_ssml(const char *text, const char *voice_name, char *out, size_t cap)
{
    return hk_tts_build_azure_ssml_ex(text, voice_name, 100, 0, out, cap);
}

char *hk_tts_build_relay_body_ex(const char *text, const char *model, const char *voice,
                                 uint8_t speed_pct)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    const char *m = (model && model[0] != '\0') ? model : HK_RELAY_DEFAULT_MODEL;
    const char *v = (voice && voice[0] != '\0') ? voice : "alloy";
    uint8_t spd = clamp_speed_pct(speed_pct);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    if (!cJSON_AddStringToObject(root, "model", m) ||
        !cJSON_AddStringToObject(root, "voice", v) ||
        !cJSON_AddStringToObject(root, "input", text) ||
        !cJSON_AddStringToObject(root, "response_format", "mp3") ||
        !cJSON_AddNumberToObject(root, "speed", (double)spd / 100.0)) {
        cJSON_Delete(root);
        return NULL;
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}

char *hk_tts_build_relay_body(const char *text, const char *model, const char *voice)
{
    return hk_tts_build_relay_body_ex(text, model, voice, 100);
}

static int minimax_pitch(int8_t pitch_pct)
{
    if (pitch_pct < -12) {
        return -12;
    }
    if (pitch_pct > 12) {
        return 12;
    }
    return (int)pitch_pct;
}

static const char *minimax_emotion(const char *tone)
{
    if (!tone) {
        return NULL;
    }
    if (strcmp(tone, "cheerful") == 0) {
        return "happy";
    }
    if (strcmp(tone, "excited") == 0) {
        return "surprised";
    }
    if (strcmp(tone, "gentle") == 0 || strcmp(tone, "whisper") == 0) {
        return "calm";
    }
    return NULL;
}

static bool is_minimax_preset_voice(const char *s)
{
    return s && strncmp(s, "Cantonese_", 10) == 0;
}

static bool is_gemini_preset_voice(const char *s)
{
    if (!s || s[0] == '\0') {
        return false;
    }
    static const char *const GEMINI_PRESETS[] = {
        "Aoede", "Zephyr", "Kore", "Leda", "Puck", "Charon", "Fenrir", "Orus",
    };
    for (size_t i = 0; i < sizeof(GEMINI_PRESETS) / sizeof(GEMINI_PRESETS[0]); i++) {
        if (strcmp(s, GEMINI_PRESETS[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool is_azure_neural_voice(const char *s)
{
    if (!s) {
        return false;
    }
    if (strncmp(s, "zh-HK-", 6) == 0) {
        return true;
    }
    size_t len = strlen(s);
    return len >= 6 && strcmp(s + len - 6, "Neural") == 0;
}

static const char *minimax_normalize_voice(const char *voice_id)
{
    if (!voice_id || voice_id[0] == '\0') {
        return HK_MINIMAX_VOICE_CUTE;
    }
    /* Migrate full-width / half-width host IDs to MiniMax's actual backend enum
     * ("Cantonese_ProfessionalHost（F)" / "(M)", U+FF08 + U+0029). */
    if (strcmp(voice_id, "Cantonese_ProfessionalHost（F）") == 0 ||
        strcmp(voice_id, "Cantonese_ProfessionalHost (F)") == 0 ||
        strcmp(voice_id, "Cantonese_ProfessionalHost(F)") == 0) {
        return HK_MINIMAX_VOICE_HOST_F;
    }
    if (strcmp(voice_id, "Cantonese_ProfessionalHost（M）") == 0 ||
        strcmp(voice_id, "Cantonese_ProfessionalHost (M)") == 0 ||
        strcmp(voice_id, "Cantonese_ProfessionalHost(M)") == 0) {
        return HK_MINIMAX_VOICE_HOST_M;
    }
    return voice_id;
}

const char *hk_tts_resolve_model(hk_tts_mode_t mode, const char *model)
{
    switch (mode) {
    case HK_TTS_MINIMAX:
        if (model && strncmp(model, "speech-", 7) == 0) {
            return model;
        }
        return HK_MINIMAX_DEFAULT_MODEL;
    case HK_TTS_GEMINI:
        if (model && strncmp(model, "gemini-", 7) == 0) {
            return model;
        }
        return HK_GEMINI_TTS_DEFAULT_MODEL;
    case HK_TTS_RELAY:
        if (model && model[0] != '\0' &&
            strncmp(model, "gemini-", 7) != 0 &&
            strncmp(model, "speech-", 7) != 0) {
            return model;
        }
        return HK_RELAY_DEFAULT_MODEL;
    case HK_TTS_AZURE:
    case HK_TTS_OFF:
    default:
        return "";
    }
}

const char *hk_tts_resolve_voice(hk_tts_mode_t mode, const char *voice)
{
    switch (mode) {
    case HK_TTS_MINIMAX: {
        const char *v = minimax_normalize_voice(voice);
        if (is_gemini_preset_voice(v) || is_azure_neural_voice(v)) {
            return HK_MINIMAX_VOICE_CUTE;
        }
        return v;
    }
    case HK_TTS_GEMINI:
        if (voice && voice_name_valid(voice) &&
            !is_minimax_preset_voice(voice) &&
            !is_azure_neural_voice(voice)) {
            return voice;
        }
        return HK_GEMINI_TTS_DEFAULT_VOICE;
    case HK_TTS_AZURE:
        if (voice && voice_name_valid(voice) &&
            !is_minimax_preset_voice(voice) &&
            !is_gemini_preset_voice(voice)) {
            return voice;
        }
        return HK_AZURE_VOICE_FEMALE;
    case HK_TTS_RELAY:
        if (voice && voice[0] != '\0' &&
            !is_minimax_preset_voice(voice) &&
            !is_gemini_preset_voice(voice)) {
            return voice;
        }
        return HK_AZURE_VOICE_FEMALE_2;
    case HK_TTS_OFF:
    default:
        return "";
    }
}

static const char *const MINIMAX_HK_PRON_RULES[] = {
    "Muse/(ˈmjuːs)",
    "muse/(ˈmjuːs)",
    "MUSE/(ˈmjuːs)",
    "hea/(hɛː)",
    "Hea/(hɛː)",
    "HEA/(hɛː)",
    "chur/(tʃɜː)",
    "Chur/(tʃɜː)",
    "app/(æp)",
    "App/(æp)",
    "Wi-Fi/(ˈwaɪfaɪ)",
    "WiFi/(ˈwaɪfaɪ)",
};

char *hk_tts_build_minimax_body_ex(const char *text, const char *model,
                                   const char *voice_id, uint8_t speed_pct,
                                   int8_t pitch_pct, const char *tone)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    const char *m = hk_tts_resolve_model(HK_TTS_MINIMAX, model);
    const char *v = hk_tts_resolve_voice(HK_TTS_MINIMAX, voice_id);
    uint8_t spd = clamp_speed_pct(speed_pct);
    int pit = minimax_pitch(pitch_pct);
    const char *emotion = minimax_emotion(tone);

    cJSON *root = cJSON_CreateObject();
    cJSON *stream_opts = cJSON_CreateObject();
    cJSON *voice_set = cJSON_CreateObject();
    cJSON *audio_set = cJSON_CreateObject();
    cJSON *pron_dict = cJSON_CreateObject();
    cJSON *pron_tone = cJSON_CreateArray();
    if (!root || !stream_opts || !voice_set || !audio_set || !pron_dict || !pron_tone) {
        cJSON_Delete(pron_tone);
        cJSON_Delete(pron_dict);
        cJSON_Delete(audio_set);
        cJSON_Delete(voice_set);
        cJSON_Delete(stream_opts);
        cJSON_Delete(root);
        return NULL;
    }

    bool ok = cJSON_AddStringToObject(root, "model", m) != NULL &&
              cJSON_AddStringToObject(root, "text", text) != NULL &&
              cJSON_AddBoolToObject(root, "stream", 1) != NULL &&
              cJSON_AddStringToObject(root, "language_boost", "Chinese,Yue") != NULL &&
              cJSON_AddStringToObject(root, "text_normalization_mode", "basic") != NULL &&
              cJSON_AddStringToObject(root, "output_format", "hex") != NULL &&
              cJSON_AddBoolToObject(stream_opts, "exclude_aggregated_audio", 1) != NULL &&
              cJSON_AddStringToObject(voice_set, "voice_id", v) != NULL &&
              cJSON_AddNumberToObject(voice_set, "speed", (double)spd / 100.0) != NULL &&
              cJSON_AddNumberToObject(voice_set, "vol", 1.0) != NULL &&
              cJSON_AddNumberToObject(voice_set, "pitch", pit) != NULL &&
              cJSON_AddNumberToObject(audio_set, "sample_rate", 32000) != NULL &&
              cJSON_AddNumberToObject(audio_set, "bitrate", 64000) != NULL &&
              cJSON_AddStringToObject(audio_set, "format", "mp3") != NULL &&
              cJSON_AddNumberToObject(audio_set, "channel", 1) != NULL;
    if (ok && emotion) {
        ok = cJSON_AddStringToObject(voice_set, "emotion", emotion) != NULL;
    }
    for (size_t i = 0; ok && i < sizeof(MINIMAX_HK_PRON_RULES) / sizeof(MINIMAX_HK_PRON_RULES[0]); i++) {
        cJSON *rule = cJSON_CreateString(MINIMAX_HK_PRON_RULES[i]);
        if (!rule || !cJSON_AddItemToArray(pron_tone, rule)) {
            cJSON_Delete(rule);
            ok = false;
        }
    }
    if (!ok) {
        cJSON_Delete(pron_tone);
        cJSON_Delete(pron_dict);
        cJSON_Delete(audio_set);
        cJSON_Delete(voice_set);
        cJSON_Delete(stream_opts);
        cJSON_Delete(root);
        return NULL;
    }
    if (!cJSON_AddItemToObject(pron_dict, "tone", pron_tone)) {
        cJSON_Delete(pron_tone);
        cJSON_Delete(pron_dict);
        cJSON_Delete(audio_set);
        cJSON_Delete(voice_set);
        cJSON_Delete(stream_opts);
        cJSON_Delete(root);
        return NULL;
    }
    if (!cJSON_AddItemToObject(root, "pronunciation_dict", pron_dict)) {
        cJSON_Delete(pron_dict);
        cJSON_Delete(audio_set);
        cJSON_Delete(voice_set);
        cJSON_Delete(stream_opts);
        cJSON_Delete(root);
        return NULL;
    }
    if (!cJSON_AddItemToObject(root, "stream_options", stream_opts)) {
        cJSON_Delete(stream_opts);
        cJSON_Delete(voice_set);
        cJSON_Delete(audio_set);
        cJSON_Delete(root);
        return NULL;
    }
    if (!cJSON_AddItemToObject(root, "voice_setting", voice_set)) {
        cJSON_Delete(voice_set);
        cJSON_Delete(audio_set);
        cJSON_Delete(root);
        return NULL;
    }
    if (!cJSON_AddItemToObject(root, "audio_setting", audio_set)) {
        cJSON_Delete(audio_set);
        cJSON_Delete(root);
        return NULL;
    }

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}

enum {
    MM_S_SCAN = 0,
    MM_S_COLON = 1,
    MM_S_QUOTE = 2,
    MM_S_HEX = 3,
};

enum {
    MM_E_SCAN = 0,
    MM_E_COLON = 1,
    MM_E_VALUE = 2,
    MM_E_DIGITS = 3,
};

enum {
    MM_M_SCAN = 0,
    MM_M_COLON = 1,
    MM_M_QUOTE = 2,
    MM_M_TEXT = 3,
};

static int hex_nibble(unsigned char c)
{
    if (c >= '0' && c <= '9') {
        return (int)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (int)(c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (int)(c - 'A');
    }
    return -1;
}

void hk_tts_minimax_sse_init(hk_minimax_sse_t *st)
{
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
}

size_t hk_tts_minimax_sse_feed(hk_minimax_sse_t *st,
                               const uint8_t *in, size_t in_len,
                               uint8_t *out, size_t out_cap)
{
    if (!st || !in || in_len == 0 || (!out && out_cap > 0)) {
        return 0;
    }

    static const char audio_key[] = "\"audio\"";
    static const size_t audio_key_len = sizeof(audio_key) - 1;
    static const char err_key[] = "\"status_code\"";
    static const size_t err_key_len = sizeof(err_key) - 1;
    static const char msg_key[] = "\"status_msg\"";
    static const size_t msg_key_len = sizeof(msg_key) - 1;

    size_t written = 0;

    for (size_t i = 0; i < in_len; i++) {
        unsigned char c = in[i];
        bool in_hex = (st->state == MM_S_HEX);

        /* Advance "audio": "..." hex stream decoder. */
        switch (st->state) {
        case MM_S_SCAN:
            if (c == (unsigned char)audio_key[st->match_pos]) {
                st->match_pos++;
                if (st->match_pos == audio_key_len) {
                    st->state = MM_S_COLON;
                    st->match_pos = 0;
                }
            } else {
                st->match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_S_COLON:
            if (c == ':') {
                st->state = MM_S_QUOTE;
            } else if (!is_ascii_space(c)) {
                st->state = MM_S_SCAN;
                st->match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_S_QUOTE:
            if (c == '"') {
                st->state = MM_S_HEX;
                st->escaped = false;
                st->has_hi = false;
                st->hi_nibble = 0;
            } else if (!is_ascii_space(c)) {
                st->state = MM_S_SCAN;
                st->match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_S_HEX:
        default:
            if (st->escaped) {
                st->escaped = false;
            } else if (c == '\\') {
                st->escaped = true;
            } else if (c == '"') {
                st->state = MM_S_SCAN;
                st->match_pos = 0;
                st->has_hi = false;
                st->hi_nibble = 0;
                st->escaped = false;
            } else {
                int nib = hex_nibble(c);
                if (nib >= 0) {
                    if (!st->has_hi) {
                        st->hi_nibble = (uint8_t)nib;
                        st->has_hi = true;
                    } else {
                        if (written < out_cap) {
                            out[written++] = (uint8_t)((st->hi_nibble << 4) | (uint8_t)nib);
                        }
                        st->has_hi = false;
                    }
                }
            }
            break;
        }

        if (in_hex) {
            continue;
        }

        /* Concurrently scan for non-zero "status_code": <num> outside hex payload. */
        if (!st->api_error || st->err_state == MM_E_DIGITS) {
            switch (st->err_state) {
            case MM_E_SCAN:
                if (c == (unsigned char)err_key[st->err_match_pos]) {
                    st->err_match_pos++;
                    if (st->err_match_pos == err_key_len) {
                        st->err_state = MM_E_COLON;
                        st->err_match_pos = 0;
                    }
                } else {
                    st->err_match_pos = (c == '"') ? 1U : 0U;
                }
                break;

            case MM_E_COLON:
                if (c == ':') {
                    st->err_state = MM_E_VALUE;
                } else if (!is_ascii_space(c)) {
                    st->err_state = MM_E_SCAN;
                    st->err_match_pos = (c == '"') ? 1U : 0U;
                }
                break;

            case MM_E_VALUE:
                if (is_ascii_space(c)) {
                    break;
                }
                if (c == '-') {
                    st->code_neg = true;
                    st->code_acc = 0;
                    st->api_error = true;
                    st->err_state = MM_E_DIGITS;
                } else if (c >= '0' && c <= '9') {
                    st->code_neg = false;
                    st->code_acc = (int32_t)(c - '0');
                    if (st->code_acc != 0) {
                        st->api_error = true;
                        st->status_code = st->code_acc;
                    }
                    st->err_state = MM_E_DIGITS;
                } else {
                    st->err_state = MM_E_SCAN;
                    st->err_match_pos = (c == '"') ? 1U : 0U;
                }
                break;

            case MM_E_DIGITS:
            default:
                if (c >= '0' && c <= '9') {
                    if (st->code_acc < 100000000) {
                        st->code_acc = st->code_acc * 10 + (int32_t)(c - '0');
                    }
                    if (st->code_acc != 0) {
                        st->api_error = true;
                    }
                    if (st->api_error) {
                        st->status_code = st->code_neg ? -st->code_acc : st->code_acc;
                    }
                } else {
                    if (st->api_error) {
                        st->status_code = st->code_neg ? -st->code_acc : st->code_acc;
                    }
                    st->err_state = MM_E_SCAN;
                    st->err_match_pos = (c == '"') ? 1U : 0U;
                }
                break;
            }
        }

        /* Concurrently scan for "status_msg": "..." outside hex payload. */
        switch (st->msg_state) {
        case MM_M_SCAN:
            if (c == (unsigned char)msg_key[st->msg_match_pos]) {
                st->msg_match_pos++;
                if (st->msg_match_pos == msg_key_len) {
                    st->msg_state = MM_M_COLON;
                    st->msg_match_pos = 0;
                }
            } else {
                st->msg_match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_M_COLON:
            if (c == ':') {
                st->msg_state = MM_M_QUOTE;
            } else if (!is_ascii_space(c)) {
                st->msg_state = MM_M_SCAN;
                st->msg_match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_M_QUOTE:
            if (c == '"') {
                st->msg_state = MM_M_TEXT;
                st->msg_escaped = false;
                st->msg_len = 0;
                st->status_msg[0] = '\0';
            } else if (!is_ascii_space(c)) {
                st->msg_state = MM_M_SCAN;
                st->msg_match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_M_TEXT:
        default:
            if (st->msg_escaped) {
                st->msg_escaped = false;
                unsigned char out_c = (c < 0x20U || c == 0x7FU) ? ' ' : c;
                if (st->msg_len + 1U < sizeof(st->status_msg)) {
                    st->status_msg[st->msg_len++] = (char)out_c;
                    st->status_msg[st->msg_len] = '\0';
                }
            } else if (c == '\\') {
                st->msg_escaped = true;
            } else if (c == '"') {
                st->msg_state = MM_M_SCAN;
                st->msg_match_pos = 0;
                st->msg_escaped = false;
            } else if (st->msg_len + 1U < sizeof(st->status_msg)) {
                unsigned char out_c = (c < 0x20U || c == 0x7FU) ? ' ' : c;
                st->status_msg[st->msg_len++] = (char)out_c;
                st->status_msg[st->msg_len] = '\0';
            }
            break;
        }
    }

    return written;
}

void hk_ring_init(hk_ring_t *r, uint8_t *storage, size_t cap)
{
    if (!r) {
        return;
    }
    r->buf = storage;
    r->cap = storage ? cap : 0;
    atomic_init(&r->head, 0);
    atomic_init(&r->tail, 0);
}

void hk_ring_reset(hk_ring_t *r)
{
    if (!r) {
        return;
    }
    atomic_store_explicit(&r->head, 0, memory_order_release);
    atomic_store_explicit(&r->tail, 0, memory_order_release);
}

size_t hk_ring_avail(const hk_ring_t *r)
{
    if (!r || !r->buf || r->cap < 2) {
        return 0;
    }
    size_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    size_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    return (h >= t) ? (h - t) : (r->cap - t + h);
}

size_t hk_ring_write(hk_ring_t *r, const uint8_t *data, size_t len)
{
    if (!r || !r->buf || r->cap < 2 || !data || len == 0) {
        return 0;
    }
    size_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    size_t t = atomic_load_explicit(&r->tail, memory_order_acquire);
    size_t used = (h >= t) ? (h - t) : (r->cap - t + h);
    size_t free_space = (r->cap - 1) - used;
    if (len > free_space) {
        len = free_space;
    }
    if (len == 0) {
        return 0;
    }
    size_t first = r->cap - h;
    if (first > len) {
        first = len;
    }
    memcpy(r->buf + h, data, first);
    if (len > first) {
        memcpy(r->buf, data + first, len - first);
    }
    size_t next_h = h + len;
    if (next_h >= r->cap) {
        next_h -= r->cap;
    }
    atomic_store_explicit(&r->head, next_h, memory_order_release);
    return len;
}

size_t hk_ring_read(hk_ring_t *r, uint8_t *out, size_t len)
{
    if (!r || !r->buf || r->cap < 2 || !out || len == 0) {
        return 0;
    }
    size_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);
    size_t h = atomic_load_explicit(&r->head, memory_order_acquire);
    size_t avail = (h >= t) ? (h - t) : (r->cap - t + h);
    if (len > avail) {
        len = avail;
    }
    if (len == 0) {
        return 0;
    }
    size_t first = r->cap - t;
    if (first > len) {
        first = len;
    }
    memcpy(out, r->buf + t, first);
    if (len > first) {
        memcpy(out + first, r->buf, len - first);
    }
    size_t next_t = t + len;
    if (next_t >= r->cap) {
        next_t -= r->cap;
    }
    atomic_store_explicit(&r->tail, next_t, memory_order_release);
    return len;
}
