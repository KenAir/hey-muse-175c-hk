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

static const char *fish_tone_prefix(const char *tone, double *temp_out)
{
    if (tone && strcmp(tone, "cheerful") == 0) {
        *temp_out = 0.85;
        return "[cheerful] ";
    }
    if (tone && strcmp(tone, "excited") == 0) {
        *temp_out = 0.85;
        return "[excited] ";
    }
    if (tone && strcmp(tone, "gentle") == 0) {
        *temp_out = 0.6;
        return "[gentle] ";
    }
    if (tone && strcmp(tone, "whisper") == 0) {
        *temp_out = 0.6;
        return "[whispering] ";
    }
    *temp_out = 0.7;
    return "";
}

char *hk_tts_build_fish_body_ex(const char *text, const char *voice_id,
                                uint8_t speed_pct, const char *tone)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    uint8_t spd = clamp_speed_pct(speed_pct);
    double temp = 0.7;
    const char *prefix = fish_tone_prefix(tone, &temp);
    size_t prefix_len = strlen(prefix);
    size_t text_len = strlen(text);
    const char *send_text = text;
    char *tagged = NULL;

    if (prefix_len > 0) {
        tagged = (char *)fmt_alloc(prefix_len + text_len + 1);
        if (!tagged) {
            return NULL;
        }
        memcpy(tagged, prefix, prefix_len);
        memcpy(tagged + prefix_len, text, text_len + 1);
        send_text = tagged;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        fmt_free(tagged);
        return NULL;
    }
    cJSON *prosody = cJSON_CreateObject();
    if (!prosody) {
        cJSON_Delete(root);
        fmt_free(tagged);
        return NULL;
    }

    bool ok = cJSON_AddStringToObject(root, "text", send_text) != NULL &&
              cJSON_AddStringToObject(root, "format", "mp3") != NULL &&
              cJSON_AddNumberToObject(root, "mp3_bitrate", 64) != NULL &&
              cJSON_AddStringToObject(root, "latency", "low") != NULL &&
              cJSON_AddNumberToObject(root, "temperature", temp) != NULL &&
              cJSON_AddNumberToObject(prosody, "speed", (double)spd / 100.0) != NULL;
    if (ok && voice_id && voice_id[0] != '\0') {
        ok = cJSON_AddStringToObject(root, "reference_id", voice_id) != NULL;
    }
    if (!ok || !cJSON_AddItemToObject(root, "prosody", prosody)) {
        cJSON_Delete(prosody);
        cJSON_Delete(root);
        fmt_free(tagged);
        return NULL;
    }
    fmt_free(tagged);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}

char *hk_tts_build_fish_body(const char *text, const char *voice_id)
{
    return hk_tts_build_fish_body_ex(text, voice_id, 100, "neutral");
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

char *hk_tts_build_minimax_body_ex(const char *text, const char *model,
                                   const char *voice_id, uint8_t speed_pct,
                                   int8_t pitch_pct, const char *tone)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    const char *m = (model && model[0] != '\0') ? model : HK_MINIMAX_DEFAULT_MODEL;
    const char *v = (voice_id && voice_id[0] != '\0') ? voice_id : HK_MINIMAX_VOICE_CUTE;
    uint8_t spd = clamp_speed_pct(speed_pct);
    int pit = minimax_pitch(pitch_pct);
    const char *emotion = minimax_emotion(tone);

    cJSON *root = cJSON_CreateObject();
    cJSON *stream_opts = cJSON_CreateObject();
    cJSON *voice_set = cJSON_CreateObject();
    cJSON *audio_set = cJSON_CreateObject();
    if (!root || !stream_opts || !voice_set || !audio_set) {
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
    if (!ok) {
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
    MM_E_AFTER_ZERO = 3,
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

        /* Concurrently scan for non-zero "status_code": <num> outside hex payload. */
        if (in_hex || st->api_error) {
            continue;
        }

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
            if (c == '-' || (c >= '1' && c <= '9')) {
                st->api_error = true;
                st->err_state = MM_E_SCAN;
                st->err_match_pos = 0;
            } else if (c == '0') {
                st->err_state = MM_E_AFTER_ZERO;
            } else {
                st->err_state = MM_E_SCAN;
                st->err_match_pos = (c == '"') ? 1U : 0U;
            }
            break;

        case MM_E_AFTER_ZERO:
        default:
            if (c >= '1' && c <= '9') {
                st->api_error = true;
                st->err_state = MM_E_SCAN;
                st->err_match_pos = 0;
            } else if (c != '0') {
                st->err_state = MM_E_SCAN;
                st->err_match_pos = (c == '"') ? 1U : 0U;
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
