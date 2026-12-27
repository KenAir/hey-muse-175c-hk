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

#include <string.h>

#include "cJSON.h"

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

char *hk_tts_build_fish_body(const char *text, const char *voice_id)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    if (!cJSON_AddStringToObject(root, "text", text)) {
        cJSON_Delete(root);
        return NULL;
    }
    if (voice_id && voice_id[0] != '\0') {
        if (!cJSON_AddStringToObject(root, "reference_id", voice_id)) {
            cJSON_Delete(root);
            return NULL;
        }
    }
    if (!cJSON_AddStringToObject(root, "format", "mp3") ||
        !cJSON_AddNumberToObject(root, "mp3_bitrate", 64)) {
        cJSON_Delete(root);
        return NULL;
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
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

size_t hk_tts_build_azure_ssml(const char *text, const char *voice_name, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!text || text[0] == '\0' || !voice_name_valid(voice_name)) {
        return 0;
    }

    static const char prefix[] = "<speak version='1.0' xml:lang='zh-HK'><voice name='";
    static const char mid[] = "'>";
    static const char suffix[] = "</voice></speak>";

    size_t pos = 0;
    if (!append_bytes(out, cap, &pos, prefix, sizeof(prefix) - 1) ||
        !append_bytes(out, cap, &pos, voice_name, strlen(voice_name)) ||
        !append_bytes(out, cap, &pos, mid, sizeof(mid) - 1)) {
        out[0] = '\0';
        return 0;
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

    if (!append_bytes(out, cap, &pos, suffix, sizeof(suffix) - 1)) {
        out[0] = '\0';
        return 0;
    }
    out[pos] = '\0';
    return pos;
}

char *hk_tts_build_relay_body(const char *text, const char *model, const char *voice)
{
    if (!text || text[0] == '\0') {
        return NULL;
    }
    const char *m = (model && model[0] != '\0') ? model : HK_RELAY_DEFAULT_MODEL;
    const char *v = (voice && voice[0] != '\0') ? voice : "alloy";

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    if (!cJSON_AddStringToObject(root, "model", m) ||
        !cJSON_AddStringToObject(root, "voice", v) ||
        !cJSON_AddStringToObject(root, "input", text) ||
        !cJSON_AddStringToObject(root, "response_format", "mp3")) {
        cJSON_Delete(root);
        return NULL;
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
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
