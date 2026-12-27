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

#include "hk_stt_format.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "hk_voice_config.h"

static const char B64_TABLE[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void write_le16(uint8_t *dst, uint16_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8) & 0xFFU);
}

static void write_le32(uint8_t *dst, uint32_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8) & 0xFFU);
    dst[2] = (uint8_t)((val >> 16) & 0xFFU);
    dst[3] = (uint8_t)((val >> 24) & 0xFFU);
}

static bool is_ascii_ws(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_model_char_ok(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-';
}

static const cJSON *obj_get_cs(const cJSON *obj, const char *key)
{
    if (!cJSON_IsObject(obj) || !key) {
        return NULL;
    }
    const cJSON *child = NULL;
    cJSON_ArrayForEach(child, obj) {
        if (child->string && strcmp(child->string, key) == 0) {
            return child;
        }
    }
    return NULL;
}

static bool finish_reason_blocked(const cJSON *cand)
{
    const cJSON *reason = obj_get_cs(cand, "finishReason");
    if (!cJSON_IsString(reason) || !reason->valuestring) {
        return false;
    }
    const char *r = reason->valuestring;
    return strcmp(r, "SAFETY") == 0 ||
           strcmp(r, "RECITATION") == 0 ||
           strcmp(r, "PROHIBITED_CONTENT") == 0 ||
           strcmp(r, "BLOCKLIST") == 0 ||
           strcmp(r, "SPII") == 0 ||
           strcmp(r, "IMAGE_SAFETY") == 0;
}

void hk_stt_write_wav_header(uint8_t hdr[HK_STT_WAV_HEADER_BYTES],
                             uint32_t pcm_bytes,
                             uint32_t sample_rate)
{
    if (!hdr) {
        return;
    }
    uint32_t byte_rate = sample_rate * 2U;
    uint32_t riff_size = pcm_bytes + 36U;

    memcpy(hdr + 0, "RIFF", 4);
    write_le32(hdr + 4, riff_size);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    write_le32(hdr + 16, 16U);        /* PCM fmt chunk size */
    write_le16(hdr + 20, 1U);         /* AudioFormat = PCM */
    write_le16(hdr + 22, 1U);         /* NumChannels = mono */
    write_le32(hdr + 24, sample_rate);
    write_le32(hdr + 28, byte_rate);
    write_le16(hdr + 32, 2U);         /* BlockAlign = 1 * 16 / 8 */
    write_le16(hdr + 34, 16U);        /* BitsPerSample */
    memcpy(hdr + 36, "data", 4);
    write_le32(hdr + 40, pcm_bytes);
}

size_t hk_stt_base64_len(size_t raw_len)
{
    if (raw_len == 0) {
        return 0;
    }
    if (raw_len > (SIZE_MAX / 4U) * 3U) {
        return 0;
    }
    size_t groups = raw_len / 3U;
    size_t rem = raw_len % 3U;
    return (groups + (rem ? 1U : 0U)) * 4U;
}

size_t hk_stt_base64_encode(const uint8_t *in, size_t len, char *out, size_t out_cap)
{
    if (len == 0) {
        if (out && out_cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }
    if (!in || !out) {
        return 0;
    }
    size_t need = hk_stt_base64_len(len);
    if (need == 0 || out_cap < need) {
        if (out_cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }

    size_t i = 0;
    size_t o = 0;
    while (i + 3U <= len) {
        uint32_t v = ((uint32_t)in[i] << 16) |
                     ((uint32_t)in[i + 1U] << 8) |
                     ((uint32_t)in[i + 2U]);
        out[o++] = B64_TABLE[(v >> 18) & 0x3FU];
        out[o++] = B64_TABLE[(v >> 12) & 0x3FU];
        out[o++] = B64_TABLE[(v >> 6) & 0x3FU];
        out[o++] = B64_TABLE[v & 0x3FU];
        i += 3U;
    }

    size_t rem = len - i;
    if (rem == 1U) {
        uint32_t v = (uint32_t)in[i] << 16;
        out[o++] = B64_TABLE[(v >> 18) & 0x3FU];
        out[o++] = B64_TABLE[(v >> 12) & 0x3FU];
        out[o++] = '=';
        out[o++] = '=';
    } else if (rem == 2U) {
        uint32_t v = ((uint32_t)in[i] << 16) |
                     ((uint32_t)in[i + 1U] << 8);
        out[o++] = B64_TABLE[(v >> 18) & 0x3FU];
        out[o++] = B64_TABLE[(v >> 12) & 0x3FU];
        out[o++] = B64_TABLE[(v >> 6) & 0x3FU];
        out[o++] = '=';
    }

    if (out_cap > o) {
        out[o] = '\0';
    }
    return o;
}

bool hk_stt_build_gemini_url(const char *model, char *out, size_t cap)
{
    if (out && cap > 0) {
        out[0] = '\0';
    }
    if (!model || !out || cap == 0) {
        return false;
    }

    size_t len = 0;
    unsigned char prev = 0;
    for (;;) {
        unsigned char c = (unsigned char)model[len];
        if (c == '\0') {
            break;
        }
        if (len >= HK_MODEL_MAX || !is_model_char_ok(c)) {
            return false;
        }
        if (len == 0 && c == '.') {
            return false;
        }
        if (prev == '.' && c == '.') {
            return false;
        }
        prev = c;
        len++;
    }
    if (len == 0) {
        return false;
    }

    int n = snprintf(out, cap,
                     "https://generativelanguage.googleapis.com/v1beta/models/%s:generateContent",
                     model);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool hk_stt_parse_gemini_response(const char *json, char *out, size_t cap)
{
    if (out && cap > 0) {
        out[0] = '\0';
    }
    if (!json || !out || cap <= 1U) {
        return false;
    }

    bool ok = false;
    size_t json_len = strlen(json);
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(json, json_len, &end, 0);
    while (end && end < json + json_len && is_ascii_ws((unsigned char)*end)) {
        end++;
    }
    if (!cJSON_IsObject(root) || !end || end != json + json_len) {
        goto done;
    }
    if (obj_get_cs(root, "error") != NULL) {
        goto done;
    }

    const cJSON *candidates = obj_get_cs(root, "candidates");
    if (!cJSON_IsArray(candidates) || !candidates->child) {
        goto done;
    }

    const cJSON *cand0 = candidates->child;
    if (!cJSON_IsObject(cand0) || finish_reason_blocked(cand0)) {
        goto done;
    }

    const cJSON *content = obj_get_cs(cand0, "content");
    const cJSON *parts = cJSON_IsObject(content)
                             ? obj_get_cs(content, "parts")
                             : NULL;
    if (!cJSON_IsArray(parts) || !parts->child) {
        goto done;
    }

    /* Pass 1: validate parts and find trimmed [first_pos, last_end) span. */
    size_t pos = 0;
    size_t first_pos = 0;
    size_t last_end = 0;
    bool seen_non_ws = false;

    const cJSON *part = NULL;
    cJSON_ArrayForEach(part, parts) {
        if (!cJSON_IsObject(part)) {
            goto done;
        }
        const cJSON *thought = obj_get_cs(part, "thought");
        if (cJSON_IsTrue(thought)) {
            continue;
        }
        const cJSON *text_item = obj_get_cs(part, "text");
        if (!text_item) {
            continue;
        }
        if (!cJSON_IsString(text_item) || !text_item->valuestring) {
            goto done;
        }
        const unsigned char *s = (const unsigned char *)text_item->valuestring;
        for (size_t i = 0; s[i] != '\0'; i++) {
            if (!is_ascii_ws(s[i])) {
                if (!seen_non_ws) {
                    first_pos = pos;
                    seen_non_ws = true;
                }
                last_end = pos + 1U;
            }
            pos++;
        }
    }

    if (!seen_non_ws || last_end <= first_pos) {
        goto done;
    }
    size_t trimmed_len = last_end - first_pos;
    if (trimmed_len >= cap) {
        goto done;
    }

    /* Pass 2: copy trimmed span into out. */
    pos = 0;
    size_t out_len = 0;
    cJSON_ArrayForEach(part, parts) {
        const cJSON *thought = obj_get_cs(part, "thought");
        if (cJSON_IsTrue(thought)) {
            continue;
        }
        const cJSON *text_item = obj_get_cs(part, "text");
        if (!text_item || !cJSON_IsString(text_item) || !text_item->valuestring) {
            continue;
        }
        const char *s = text_item->valuestring;
        size_t slen = strlen(s);
        size_t seg_end = pos + slen;
        if (seg_end > first_pos && pos < last_end) {
            size_t copy_start = (first_pos > pos) ? (first_pos - pos) : 0;
            size_t copy_end = (last_end < seg_end) ? (last_end - pos) : slen;
            size_t n = copy_end - copy_start;
            memcpy(out + out_len, s + copy_start, n);
            out_len += n;
        }
        pos = seg_end;
    }
    out[out_len] = '\0';
    ok = (out_len > 0);

done:
    if (root) {
        cJSON_Delete(root);
    }
    if (!ok) {
        out[0] = '\0';
    }
    return ok;
}

static unsigned char stt_ascii_lower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

bool hk_stt_url_is_chat_completions(const char *url)
{
    if (!url) {
        return false;
    }
    static const char needle[] = "/chat/completions";
    const size_t nlen = sizeof(needle) - 1U;
    for (size_t i = 0; url[i] != '\0'; i++) {
        size_t j = 0;
        while (j < nlen && url[i + j] != '\0' &&
               stt_ascii_lower((unsigned char)url[i + j]) == (unsigned char)needle[j]) {
            j++;
        }
        if (j == nlen) {
            return true;
        }
    }
    return false;
}

bool hk_stt_parse_openai_response(const char *json, char *out, size_t cap)
{
    if (out && cap > 0) {
        out[0] = '\0';
    }
    if (!json || !out || cap <= 1U) {
        return false;
    }

    bool ok = false;
    size_t json_len = strlen(json);
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(json, json_len, &end, 0);
    while (end && end < json + json_len && is_ascii_ws((unsigned char)*end)) {
        end++;
    }
    if (!cJSON_IsObject(root) || !end || end != json + json_len) {
        goto done;
    }
    if (obj_get_cs(root, "error") != NULL) {
        goto done;
    }

    const char *raw = NULL;
    const cJSON *text_item = obj_get_cs(root, "text");
    if (cJSON_IsString(text_item) && text_item->valuestring) {
        raw = text_item->valuestring;
    } else {
        const cJSON *choices = obj_get_cs(root, "choices");
        const cJSON *c0 = (cJSON_IsArray(choices) && choices->child) ? choices->child : NULL;
        const cJSON *msg = cJSON_IsObject(c0) ? obj_get_cs(c0, "message") : NULL;
        const cJSON *content = cJSON_IsObject(msg) ? obj_get_cs(msg, "content") : NULL;
        if (cJSON_IsString(content) && content->valuestring) {
            raw = content->valuestring;
        }
    }
    if (!raw) {
        goto done;
    }

    /* Skip leading whitespace and any <think>...</think> reasoning preamble. */
    const char *p = raw;
    while (*p != '\0' && is_ascii_ws((unsigned char)*p)) {
        p++;
    }
    if (strncmp(p, "<think>", 7) == 0) {
        const char *close = strstr(p + 7, "</think>");
        if (close) {
            p = close + 8;
        }
    }
    while (*p != '\0' && is_ascii_ws((unsigned char)*p)) {
        p++;
    }

    size_t len = strlen(p);
    while (len > 0 && is_ascii_ws((unsigned char)p[len - 1U])) {
        len--;
    }
    if (len == 0 || len >= cap) {
        goto done;
    }
    memcpy(out, p, len);
    out[len] = '\0';
    ok = true;

done:
    if (root) {
        cJSON_Delete(root);
    }
    if (!ok) {
        out[0] = '\0';
    }
    return ok;
}
