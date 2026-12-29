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

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "hk_tts_format.h"
#include "hk_tts_router.h"
#include "hk_voice_config.h"
#include "hk_voice_presets.h"
#include "nvs_flash.h"

static const char *s_last_test_phrase = NULL;
static unsigned s_test_cb_calls = 0;
static bool s_test_cb_result = true;

static bool fake_test_playback(const char *text)
{
    s_last_test_phrase = text;
    s_test_cb_calls++;
    return s_test_cb_result;
}

static bool is_valid_utf8(const unsigned char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        unsigned char b0 = s[i];
        if (b0 < 0x80U) {
            i++;
        } else if ((b0 & 0xE0U) == 0xC0U) {
            if (b0 < 0xC2U || i + 1 >= len || (s[i + 1] & 0xC0U) != 0x80U) {
                return false;
            }
            i += 2;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            if (i + 2 >= len || (s[i + 1] & 0xC0U) != 0x80U || (s[i + 2] & 0xC0U) != 0x80U) {
                return false;
            }
            if ((b0 == 0xE0U && s[i + 1] < 0xA0U) || (b0 == 0xEDU && s[i + 1] >= 0xA0U)) {
                return false;
            }
            i += 3;
        } else if ((b0 & 0xF8U) == 0xF0U) {
            if (i + 3 >= len || (s[i + 1] & 0xC0U) != 0x80U ||
                (s[i + 2] & 0xC0U) != 0x80U || (s[i + 3] & 0xC0U) != 0x80U) {
                return false;
            }
            if ((b0 == 0xF0U && s[i + 1] < 0x90U) || (b0 == 0xF4U && s[i + 1] >= 0x90U) || b0 > 0xF4U) {
                return false;
            }
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

static void test_sanitize(void)
{
    char out[512];

    size_t n = hk_tts_sanitize_text("**今日天氣**：25°C，見 https://hko.gov.hk/a", out, sizeof(out));
    assert(n > 0 && n == strlen(out));
    assert(is_valid_utf8((const unsigned char *)out, n));
    assert(strstr(out, "**") == NULL);
    assert(strstr(out, "https://") == NULL);
    assert(strcmp(out, "今日天氣：25°C，見") == 0);

    n = hk_tts_sanitize_text("  # __標題__  `code`  http://example.com/x，繼續  \n\t ", out, sizeof(out));
    assert(strcmp(out, "標題 code ，繼續") == 0);

    n = hk_tts_sanitize_text("   **##**   ` `   https://example.com  ", out, sizeof(out));
    assert(n == 0 && out[0] == '\0');

    n = hk_tts_sanitize_text(NULL, out, sizeof(out));
    assert(n == 0 && out[0] == '\0');

    /* 200 copies of "廣" (3 bytes each = 600 bytes) fits HK_TTS_MAX_TEXT_BYTES. */
    char long_zh[601];
    size_t off = 0;
    for (int i = 0; i < 200; i++) {
        memcpy(long_zh + off, "廣", 3);
        off += 3;
    }
    long_zh[off] = '\0';
    n = hk_tts_sanitize_text(long_zh, out, sizeof(out));
    assert(n == 510);
    assert(is_valid_utf8((const unsigned char *)out, n));
    char too_long_zh[700];
    off = 0;
    for (int i = 0; i < 220; i++) {
        memcpy(too_long_zh + off, "廣", 3);
        off += 3;
    }
    too_long_zh[off] = '\0';
    char out_big[700];
    n = hk_tts_sanitize_text(too_long_zh, out_big, sizeof(out_big));
    assert(n == 600 && n == HK_TTS_MAX_TEXT_BYTES);
    assert(is_valid_utf8((const unsigned char *)out_big, n));

    /* Small caller cap (10 bytes -> max 9 bytes -> 3 chars). */
    char tiny[10];
    n = hk_tts_sanitize_text("廣東話測試", tiny, sizeof(tiny));
    assert(n == 9);
    assert(strcmp(tiny, "廣東話") == 0);

    /* 4-byte emoji UTF-8 boundary and invalid continuation byte skipped cleanly. */
    char emoji_tiny[7];
    n = hk_tts_sanitize_text("A\xF0\x9F\x98\x80" "B", emoji_tiny, sizeof(emoji_tiny));
    assert(n == 6 && is_valid_utf8((const unsigned char *)emoji_tiny, n));
    char emoji_cut[5];
    n = hk_tts_sanitize_text("A\xF0\x9F\x98\x80", emoji_cut, sizeof(emoji_cut));
    assert(n == 1 && strcmp(emoji_cut, "A") == 0);
    n = hk_tts_sanitize_text("A\xE5\xBB", out, sizeof(out));
    assert(n == 1 && strcmp(out, "A") == 0);
    n = hk_tts_sanitize_text("A\xFF" "B", out, sizeof(out));
    assert(n == 2 && strcmp(out, "AB") == 0);
}

static void assert_json_str(const cJSON *obj, const char *key, const char *expected)
{
    const cJSON *item = cJSON_GetObjectItem(obj, key);
    assert(cJSON_IsString(item) && item->valuestring != NULL);
    assert(strcmp(item->valuestring, expected) == 0);
}

static void assert_json_num(const cJSON *obj, const char *key, double expected)
{
    const cJSON *item = cJSON_GetObjectItem(obj, key);
    assert(cJSON_IsNumber(item));
    assert(item->valuedouble == expected);
}

static cJSON *parse_json(const char *s)
{
    assert(s != NULL);
    cJSON *root = cJSON_ParseWithLength(s, strlen(s));
    assert(root != NULL);
    return root;
}

static void test_builders(void)
{
    char *gm_def = hk_tts_build_gemini_body("你好", "");
    assert(gm_def != NULL);
    cJSON *g1 = parse_json(gm_def);
    const cJSON *contents = cJSON_GetObjectItem(g1, "contents");
    assert(cJSON_IsArray(contents) && contents->child != NULL);
    const cJSON *parts = cJSON_GetObjectItem(contents->child, "parts");
    assert(cJSON_IsArray(parts) && parts->child != NULL);
    const char *ptxt = cJSON_GetStringValue(cJSON_GetObjectItem(parts->child, "text"));
    assert(ptxt != NULL && strstr(ptxt, "廣東話") != NULL && strstr(ptxt, "你好") != NULL);
    const cJSON *gen = cJSON_GetObjectItem(g1, "generationConfig");
    assert(cJSON_IsObject(gen));
    const cJSON *mods = cJSON_GetObjectItem(gen, "responseModalities");
    assert(cJSON_IsArray(mods) && mods->child && strcmp(mods->child->valuestring, "AUDIO") == 0);
    const cJSON *prebuilt = cJSON_GetObjectItem(
        cJSON_GetObjectItem(cJSON_GetObjectItem(gen, "speechConfig"), "voiceConfig"),
        "prebuiltVoiceConfig");
    assert_json_str(prebuilt, "voiceName", HK_GEMINI_TTS_DEFAULT_VOICE);
    cJSON_Delete(g1);
    cJSON_free(gm_def);

    char *gm_ex = hk_tts_build_gemini_body_ex("今日好開心", "Zephyr", 120, "cheerful");
    assert(gm_ex != NULL);
    cJSON *g2 = parse_json(gm_ex);
    const char *ptxt2 = cJSON_GetStringValue(cJSON_GetObjectItem(
        cJSON_GetObjectItem(cJSON_GetObjectItem(g2, "contents")->child, "parts")->child, "text"));
    assert(ptxt2 != NULL && strstr(ptxt2, "開心活潑") != NULL && strstr(ptxt2, "語速稍快") != NULL);
    const cJSON *prebuilt2 = cJSON_GetObjectItem(
        cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(g2, "generationConfig"), "speechConfig"), "voiceConfig"),
        "prebuiltVoiceConfig");
    assert_json_str(prebuilt2, "voiceName", "Zephyr");
    cJSON_Delete(g2);
    cJSON_free(gm_ex);

    /* Invalid voice name safely falls back to default voice. */
    char *gm_badv = hk_tts_build_gemini_body_ex("細聲啲", "bad voice!", 80, "whisper");
    assert(gm_badv != NULL);
    cJSON *g3 = parse_json(gm_badv);
    const cJSON *prebuilt3 = cJSON_GetObjectItem(
        cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(g3, "generationConfig"), "speechConfig"), "voiceConfig"),
        "prebuiltVoiceConfig");
    assert_json_str(prebuilt3, "voiceName", HK_GEMINI_TTS_DEFAULT_VOICE);
    cJSON_Delete(g3);
    cJSON_free(gm_badv);

    assert(hk_tts_build_gemini_body("", "Aoede") == NULL);

    char ssml[512];
    size_t sn = hk_tts_build_azure_ssml("<script>&\"'ok", HK_AZURE_VOICE_FEMALE, ssml, sizeof(ssml));
    assert(sn > 0 && sn == strlen(ssml));
    assert(strcmp(ssml,
                  "<speak version='1.0' xml:lang='zh-HK'>"
                  "<voice name='zh-HK-HiuMaanNeural'>"
                  "&lt;script&gt;&amp;&quot;&apos;ok"
                  "</voice></speak>") == 0);

    sn = hk_tts_build_azure_ssml_ex("早唞", HK_AZURE_VOICE_MALE, 110, -5, ssml, sizeof(ssml));
    assert(sn > 0 && sn == strlen(ssml));
    assert(strcmp(ssml,
                  "<speak version='1.0' xml:lang='zh-HK'>"
                  "<voice name='zh-HK-WanLungNeural'>"
                  "<prosody rate='+10%' pitch='-5%'>早唞</prosody>"
                  "</voice></speak>") == 0);

    /* Bad voice_name values must be rejected outright. */
    assert(hk_tts_build_azure_ssml("hi", "zh-HK'><evil/>", ssml, sizeof(ssml)) == 0);
    assert(ssml[0] == '\0');
    assert(hk_tts_build_azure_ssml("hi", "", ssml, sizeof(ssml)) == 0);
    assert(hk_tts_build_azure_ssml("hi", "bad voice", ssml, sizeof(ssml)) == 0);
    assert(hk_tts_build_azure_ssml("hi", HK_AZURE_VOICE_FEMALE, ssml, 20) == 0);
    assert(ssml[0] == '\0');

    char *relay = hk_tts_build_relay_body("早唞", "gpt-tts", "nova");
    assert(relay != NULL);
    cJSON *r1 = parse_json(relay);
    assert_json_str(r1, "model", "gpt-tts");
    assert_json_str(r1, "voice", "nova");
    assert_json_str(r1, "input", "早唞");
    assert_json_str(r1, "response_format", "mp3");
    assert(fabs(cJSON_GetObjectItem(r1, "speed")->valuedouble - 1.0) < 1e-6);
    cJSON_Delete(r1);
    cJSON_free(relay);

    char *relay_ex = hk_tts_build_relay_body_ex("快啲講", "tts-1-hd", "shimmer", 125);
    assert(relay_ex != NULL);
    cJSON *rx = parse_json(relay_ex);
    assert(fabs(cJSON_GetObjectItem(rx, "speed")->valuedouble - 1.25) < 1e-6);
    cJSON_Delete(rx);
    cJSON_free(relay_ex);

    char *relay_def = hk_tts_build_relay_body("早唞", "", "");
    assert(relay_def != NULL);
    cJSON *r2 = parse_json(relay_def);
    assert_json_str(r2, "model", HK_RELAY_DEFAULT_MODEL);
    assert_json_str(r2, "voice", "alloy");
    cJSON_Delete(r2);
    cJSON_free(relay_def);

    /* MiniMax Global t2a_v2 builder: defaults, pitch clamp, emotion mapping. */
    assert(hk_tts_build_minimax_body_ex("", "", "", 100, 0, "neutral") == NULL);
    assert(hk_tts_build_minimax_body_ex(NULL, "", "", 100, 0, "neutral") == NULL);

    char *mm_def = hk_tts_build_minimax_body_ex("你好呀", "", "", 100, 0, "neutral");
    assert(mm_def != NULL);
    cJSON *m1 = parse_json(mm_def);
    assert_json_str(m1, "model", HK_MINIMAX_DEFAULT_MODEL);
    assert_json_str(m1, "text", "你好呀");
    assert(cJSON_IsTrue(cJSON_GetObjectItem(m1, "stream")));
    const cJSON *mso = cJSON_GetObjectItem(m1, "stream_options");
    assert(cJSON_IsObject(mso) && cJSON_IsTrue(cJSON_GetObjectItem(mso, "exclude_aggregated_audio")));
    assert_json_str(m1, "language_boost", "Chinese,Yue");
    assert_json_str(m1, "text_normalization_mode", "basic");
    assert_json_str(m1, "output_format", "hex");
    const cJSON *mpd = cJSON_GetObjectItem(m1, "pronunciation_dict");
    assert(cJSON_IsObject(mpd));
    const cJSON *mpt = cJSON_GetObjectItem(mpd, "tone");
    assert(cJSON_IsArray(mpt) && cJSON_GetArraySize(mpt) >= 6);
    bool has_muse_rule = false;
    bool has_hea_rule = false;
    for (int i = 0; i < cJSON_GetArraySize(mpt); i++) {
        const cJSON *item = cJSON_GetArrayItem(mpt, i);
        if (cJSON_IsString(item) && strcmp(item->valuestring, "Muse/(ˈmjuːs)") == 0) {
            has_muse_rule = true;
        }
        if (cJSON_IsString(item) && strcmp(item->valuestring, "hea/(hɛː)") == 0) {
            has_hea_rule = true;
        }
    }
    assert(has_muse_rule && has_hea_rule);
    const cJSON *mvs = cJSON_GetObjectItem(m1, "voice_setting");
    assert(cJSON_IsObject(mvs));
    assert_json_str(mvs, "voice_id", HK_MINIMAX_VOICE_CUTE);
    assert(fabs(cJSON_GetObjectItem(mvs, "speed")->valuedouble - 1.0) < 1e-6);
    assert(fabs(cJSON_GetObjectItem(mvs, "vol")->valuedouble - 1.0) < 1e-6);
    assert_json_num(mvs, "pitch", 0.0);
    assert(cJSON_GetObjectItem(mvs, "emotion") == NULL);
    const cJSON *mas = cJSON_GetObjectItem(m1, "audio_setting");
    assert(cJSON_IsObject(mas));
    assert_json_num(mas, "sample_rate", 32000.0);
    assert_json_num(mas, "bitrate", 64000.0);
    assert_json_str(mas, "format", "mp3");
    assert_json_num(mas, "channel", 1.0);
    cJSON_Delete(m1);
    cJSON_free(mm_def);

    char *mm_lo = hk_tts_build_minimax_body_ex("好開心", "speech-2.8-hd", HK_MINIMAX_VOICE_GENTLE,
                                               120, -15, "cheerful");
    cJSON *m2 = parse_json(mm_lo);
    assert_json_str(m2, "model", "speech-2.8-hd");
    const cJSON *mvs2 = cJSON_GetObjectItem(m2, "voice_setting");
    assert_json_str(mvs2, "voice_id", HK_MINIMAX_VOICE_GENTLE);
    assert(fabs(cJSON_GetObjectItem(mvs2, "speed")->valuedouble - 1.2) < 1e-6);
    assert_json_num(mvs2, "pitch", -12.0);
    assert_json_str(mvs2, "emotion", "happy");
    cJSON_Delete(m2);
    cJSON_free(mm_lo);

    char *mm_hi = hk_tts_build_minimax_body_ex("嘩", NULL, NULL, 90, 15, "excited");
    cJSON *m3 = parse_json(mm_hi);
    const cJSON *mvs3 = cJSON_GetObjectItem(m3, "voice_setting");
    assert_json_num(mvs3, "pitch", 12.0);
    assert_json_str(mvs3, "emotion", "surprised");
    cJSON_Delete(m3);
    cJSON_free(mm_hi);

    char *mm_gentle = hk_tts_build_minimax_body_ex("慢慢講", NULL, NULL, 100, 3, "gentle");
    cJSON *m4 = parse_json(mm_gentle);
    assert_json_str(cJSON_GetObjectItem(m4, "voice_setting"), "emotion", "calm");
    cJSON_Delete(m4);
    cJSON_free(mm_gentle);

    char *mm_whisper = hk_tts_build_minimax_body_ex("細聲", NULL, NULL, 100, 0, "whisper");
    cJSON *m5 = parse_json(mm_whisper);
    assert_json_str(cJSON_GetObjectItem(m5, "voice_setting"), "emotion", "calm");
    cJSON_Delete(m5);
    cJSON_free(mm_whisper);

    /* Legacy full-width and doc half-width ProfessionalHost IDs normalize to backend enum. */
    char *mm_host_f = hk_tts_build_minimax_body_ex("新聞", NULL, "Cantonese_ProfessionalHost（F）", 100, 0, "neutral");
    cJSON *m6 = parse_json(mm_host_f);
    assert_json_str(cJSON_GetObjectItem(m6, "voice_setting"), "voice_id", HK_MINIMAX_VOICE_HOST_F);
    cJSON_Delete(m6);
    cJSON_free(mm_host_f);

    char *mm_host_f_hw = hk_tts_build_minimax_body_ex("新聞", NULL, "Cantonese_ProfessionalHost (F)", 100, 0, "neutral");
    cJSON *m6b = parse_json(mm_host_f_hw);
    assert_json_str(cJSON_GetObjectItem(m6b, "voice_setting"), "voice_id", HK_MINIMAX_VOICE_HOST_F);
    cJSON_Delete(m6b);
    cJSON_free(mm_host_f_hw);

    char *mm_host_m = hk_tts_build_minimax_body_ex("新聞", NULL, "Cantonese_ProfessionalHost (M)", 100, 0, "neutral");
    cJSON *m7 = parse_json(mm_host_m);
    assert_json_str(cJSON_GetObjectItem(m7, "voice_setting"), "voice_id", HK_MINIMAX_VOICE_HOST_M);
    cJSON_Delete(m7);
    cJSON_free(mm_host_m);

    /* Cross-engine model & voice compatibility guards when switching engines on device. */
    assert(strcmp(hk_tts_resolve_model(HK_TTS_MINIMAX, "gemini-2.5-flash-preview-tts"), HK_MINIMAX_DEFAULT_MODEL) == 0);
    assert(strcmp(hk_tts_resolve_model(HK_TTS_MINIMAX, "speech-02-turbo"), "speech-02-turbo") == 0);
    assert(strcmp(hk_tts_resolve_model(HK_TTS_GEMINI, "speech-2.8-turbo"), HK_GEMINI_TTS_DEFAULT_MODEL) == 0);
    assert(strcmp(hk_tts_resolve_model(HK_TTS_GEMINI, "gemini-2.5-pro-preview-tts"), "gemini-2.5-pro-preview-tts") == 0);
    assert(strcmp(hk_tts_resolve_model(HK_TTS_RELAY, "speech-2.8-turbo"), HK_RELAY_DEFAULT_MODEL) == 0);
    assert(strcmp(hk_tts_resolve_model(HK_TTS_RELAY, "gemini-2.5-flash-preview-tts"), HK_RELAY_DEFAULT_MODEL) == 0);
    assert(strcmp(hk_tts_resolve_model(HK_TTS_RELAY, "kokoro"), "kokoro") == 0);

    assert(strcmp(hk_tts_resolve_voice(HK_TTS_MINIMAX, "Aoede"), HK_MINIMAX_VOICE_CUTE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_MINIMAX, HK_AZURE_VOICE_FEMALE_2), HK_MINIMAX_VOICE_CUTE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_MINIMAX, "moss_audio_custom_1"), "moss_audio_custom_1") == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_GEMINI, HK_MINIMAX_VOICE_HOST_F), HK_GEMINI_TTS_DEFAULT_VOICE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_GEMINI, HK_AZURE_VOICE_MALE), HK_GEMINI_TTS_DEFAULT_VOICE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_GEMINI, "Kore"), "Kore") == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_AZURE, HK_MINIMAX_VOICE_HOST_F), HK_AZURE_VOICE_FEMALE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_AZURE, "Aoede"), HK_AZURE_VOICE_FEMALE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_AZURE, HK_AZURE_VOICE_MALE), HK_AZURE_VOICE_MALE) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_RELAY, HK_MINIMAX_VOICE_CUTE), HK_AZURE_VOICE_FEMALE_2) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_RELAY, "Aoede"), HK_AZURE_VOICE_FEMALE_2) == 0);
    assert(strcmp(hk_tts_resolve_voice(HK_TTS_RELAY, "zf_xiaoxiao"), "zf_xiaoxiao") == 0);

    /* Switching from Gemini to MiniMax falls back cleanly in built payload. */
    char *mm_from_gm = hk_tts_build_minimax_body_ex("測試", "gemini-2.5-flash-preview-tts", "Aoede", 100, 0, "neutral");
    cJSON *m8 = parse_json(mm_from_gm);
    assert_json_str(m8, "model", HK_MINIMAX_DEFAULT_MODEL);
    assert_json_str(cJSON_GetObjectItem(m8, "voice_setting"), "voice_id", HK_MINIMAX_VOICE_CUTE);
    cJSON_Delete(m8);
    cJSON_free(mm_from_gm);
}

static void test_ring(void)
{
    uint8_t storage[8];
    hk_ring_t r;
    hk_ring_init(&r, storage, sizeof(storage));
    assert(hk_ring_avail(&r) == 0);

    const uint8_t d1[6] = {1, 2, 3, 4, 5, 6};
    assert(hk_ring_write(&r, d1, 6) == 6);
    assert(hk_ring_avail(&r) == 6);

    /* Usable capacity is 7 (cap - 1), so writing 5 bytes stores only 1. */
    const uint8_t d2[5] = {7, 8, 9, 10, 11};
    assert(hk_ring_write(&r, d2, 5) == 1);
    assert(hk_ring_avail(&r) == 7);
    assert(hk_ring_write(&r, d2, 1) == 0);

    /* Partial read frees 4 bytes, allowing wrap-around write of 4 bytes. */
    uint8_t out[8];
    assert(hk_ring_read(&r, out, 4) == 4);
    assert(out[0] == 1 && out[1] == 2 && out[2] == 3 && out[3] == 4);
    assert(hk_ring_avail(&r) == 3);

    const uint8_t d3[4] = {20, 21, 22, 23};
    assert(hk_ring_write(&r, d3, 4) == 4);
    assert(hk_ring_avail(&r) == 7);

    assert(hk_ring_read(&r, out, sizeof(out)) == 7);
    const uint8_t exp[7] = {5, 6, 7, 20, 21, 22, 23};
    assert(memcmp(out, exp, sizeof(exp)) == 0);
    assert(hk_ring_avail(&r) == 0);

    assert(hk_ring_write(&r, d1, 3) == 3);
    hk_ring_reset(&r);
    assert(hk_ring_avail(&r) == 0);
    assert(hk_ring_read(&r, out, 4) == 0);
}

static void test_router_state_machine(void)
{
    assert(nvs_flash_init() == 0);
    assert(hk_voice_config_init() == 0);
    hk_tts_host_reset();

    const muse_tts_provider_t *p = hk_tts_get_provider();
    assert(p && p->start && p->read && p->state && p->cancel);
    assert(p->state() == MUSE_TTS_IDLE);

    /* Default mode is HK_TTS_OFF -> start() declines cleanly. */
    assert(p->start("你好") == false);
    assert(p->state() == MUSE_TTS_IDLE);

    /* Gemini without key declines. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_GEMINI) == 0);
    assert(hk_voice_config_set_tts_key("") == 0);
    assert(p->start("你好") == false);

    /* Azure without key declines. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_AZURE) == 0);
    assert(p->start("你好") == false);

    /* Relay without URL declines. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_RELAY) == 0);
    assert(hk_voice_config_set_tts_url("") == 0);
    assert(p->start("你好") == false);

    /* Configure valid Gemini provider. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_GEMINI) == 0);
    assert(hk_voice_config_set_tts_key("AIza-test-dummy-0001") == 0);
    assert(hk_voice_config_set_ui_zh_hk(true) == 0);

    /* Markdown/URL-only text declines cleanly. */
    assert(p->start("** ** https://example.com") == false);
    assert(p->state() == MUSE_TTS_IDLE);

    /* Test speak without playback callback returns false cleanly. */
    assert(hk_tts_test_speak() == false);

    /* Install playback callback and verify zh-HK and EN phrases. */
    hk_tts_set_test_playback_cb(fake_test_playback);
    assert(hk_tts_test_speak() == true);
    assert(s_test_cb_calls == 1);
    assert(strcmp(s_last_test_phrase, HK_TEST_PHRASE_ZH_HK) == 0);

    assert(hk_voice_config_set_ui_zh_hk(false) == 0);
    assert(hk_tts_test_speak() == true);
    assert(s_test_cb_calls == 2);
    assert(strcmp(s_last_test_phrase, HK_TEST_PHRASE_EN) == 0);

    s_test_cb_result = false;
    assert(hk_tts_test_speak() == false);
    s_test_cb_result = true;

    /* Active request lifecycle: start -> begin -> push -> read -> finish -> drain. */
    assert(p->start("**今日** https://hko.gov.hk 好天氣") == true);
    assert(p->state() == MUSE_TTS_RUNNING);
    uint32_t g1 = hk_tts_host_last_gen();
    assert(g1 != 0);
    assert(strcmp(hk_tts_host_last_text(), "今日 好天氣") == 0);

    const uint8_t chunk1[4] = {0xFF, 0xFB, 0x50, 0x00};
    const uint8_t chunk2[3] = {0x01, 0x02, 0x03};
    uint8_t buf[16];

    /* Before begin_req binds ring_gen, read returns 0. */
    assert(p->read(buf, sizeof(buf)) == 0);
    assert(hk_tts_host_begin_req(g1) == true);
    assert(hk_tts_host_push_chunk(g1, chunk1, sizeof(chunk1)) == sizeof(chunk1));
    assert(p->read(buf, 2) == 2);
    assert(buf[0] == 0xFF && buf[1] == 0xFB);

    assert(hk_tts_host_push_chunk(g1, chunk2, sizeof(chunk2)) == sizeof(chunk2));
    hk_tts_host_finish_req(g1, true);
    assert(p->state() == MUSE_TTS_DONE);
    assert(p->read(buf, sizeof(buf)) == 5);
    static const uint8_t exp2[5] = {0x50, 0x00, 0x01, 0x02, 0x03};
    assert(memcmp(buf, exp2, sizeof(exp2)) == 0);
    assert(p->read(buf, sizeof(buf)) == 0);

    /* Stale generation must be unable to write or overwrite state after cancel/start. */
    assert(p->start("第二句") == true);
    uint32_t g2 = hk_tts_host_last_gen();
    assert(g2 != g1);
    assert(hk_tts_host_begin_req(g2) == true);
    assert(hk_tts_host_push_chunk(g2, chunk1, sizeof(chunk1)) == sizeof(chunk1));

    p->cancel();
    assert(p->state() == MUSE_TTS_IDLE);
    assert(p->read(buf, sizeof(buf)) == 0);
    assert(hk_tts_host_push_chunk(g2, chunk2, sizeof(chunk2)) == 0);
    hk_tts_host_finish_req(g2, true);
    assert(p->state() == MUSE_TTS_IDLE);

    /* New start() before worker resets ring must never return g2's stale bytes. */
    assert(p->start("第三句") == true);
    uint32_t g3 = hk_tts_host_last_gen();
    assert(g3 != g2);
    assert(p->read(buf, sizeof(buf)) == 0);
    assert(hk_tts_host_begin_req(g2) == false);
    assert(hk_tts_host_begin_req(g3) == true);
    assert(p->read(buf, sizeof(buf)) == 0);

    /* Declining start() must still invalidate the previously running request. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_OFF) == 0);
    assert(p->start("第四句") == false);
    assert(p->state() == MUSE_TTS_IDLE);
    assert(p->read(buf, sizeof(buf)) == 0);
    hk_tts_host_finish_req(g3, true);
    assert(p->state() == MUSE_TTS_IDLE);

    /* Relay URL works without tts_key (optional Bearer). */
    assert(hk_voice_config_set_tts_mode(HK_TTS_RELAY) == 0);
    assert(hk_voice_config_set_tts_key("") == 0);
    assert(hk_voice_config_set_tts_url("https://relay.example.com/v1/audio/speech") == 0);
    assert(p->start("測試 Relay") == true);
    uint32_t g4 = hk_tts_host_last_gen();
    assert(g4 != g3);
    hk_tts_host_finish_req(g4, false);
    assert(p->state() == MUSE_TTS_FAILED);

    /* Azure with valid key + region starts cleanly. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_AZURE) == 0);
    assert(hk_voice_config_set_tts_key("az-test-dummy-0001") == 0);
    assert(hk_voice_config_set_tts_region("eastasia") == 0);
    assert(p->start("測試 Azure") == true);
    uint32_t g5 = hk_tts_host_last_gen();
    assert(g5 != g4);
    p->cancel();
    assert(p->state() == MUSE_TTS_IDLE);

    /* MiniMax requires tts_key; with key it starts cleanly. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_MINIMAX) == 0);
    assert(hk_voice_config_set_tts_key("") == 0);
    assert(p->start("測試 MiniMax") == false);
    assert(hk_voice_config_set_tts_key("mm-test-dummy-0001") == 0);
    assert(p->start("測試 MiniMax") == true);
    uint32_t g6 = hk_tts_host_last_gen();
    assert(g6 != g5);
    p->cancel();
    assert(p->state() == MUSE_TTS_IDLE);

    /* hk_tts_test_speak() also returns false when TTS is turned OFF. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_OFF) == 0);
    assert(hk_tts_test_speak() == false);
}

static void test_sentence_split_and_id3(void)
{
    const char *multi = "  你好嗎，今日天氣好好呀。我哋去飲茶啦！  ";
    size_t off = 0;
    size_t clen = 0;
    size_t next = hk_tts_next_sentence(multi, off, 120, &clen);
    assert(next > off && clen > 0);
    assert(is_valid_utf8((const unsigned char *)(multi + (next - clen)), clen));
    assert(clen == strlen("你好嗎，今日天氣好好呀。"));
    assert(memcmp(multi + (next - clen), "你好嗎，今日天氣好好呀。", clen) == 0);
    off = next;

    next = hk_tts_next_sentence(multi, off, 120, &clen);
    assert(next > off && clen == strlen("我哋去飲茶啦！"));
    assert(memcmp(multi + (next - clen), "我哋去飲茶啦！", clen) == 0);
    off = next;

    next = hk_tts_next_sentence(multi, off, 120, &clen);
    assert(next == 0 && clen == 0);

    /* Decimal point must not split 25.5°C. */
    const char *dec = "今日氣溫係25.5度好舒服。";
    next = hk_tts_next_sentence(dec, 0, 120, &clen);
    assert(next > 0 && clen == strlen(dec));

    /* Long unpunctuated CJK splits strictly on UTF-8 boundary <= max_bytes. */
    char long_zh[301];
    size_t lpos = 0;
    for (int i = 0; i < 100; i++) {
        memcpy(long_zh + lpos, "廣", 3);
        lpos += 3;
    }
    long_zh[lpos] = '\0';
    off = 0;
    size_t total_out = 0;
    while ((next = hk_tts_next_sentence(long_zh, off, 50, &clen)) != 0) {
        assert(clen > 0 && clen <= 50 && (clen % 3) == 0);
        assert(is_valid_utf8((const unsigned char *)(long_zh + (next - clen)), clen));
        total_out += clen;
        off = next;
    }
    assert(total_out == 300);

    /* ID3v2 header stripped across split reads (tag size = 5 bytes -> 15 bytes total). */
    const uint8_t part1[12] = {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 5, 'A', 'B'};
    const uint8_t part2[7] = {'C', 'D', 'E', 0xFF, 0xFB, 0x50, 0x00};
    size_t skip_rem = 0;
    assert(hk_tts_strip_id3v2(part1, sizeof(part1), &skip_rem) == 12);
    assert(skip_rem == 3);
    assert(hk_tts_strip_id3v2(part2, sizeof(part2), &skip_rem) == 3);
    assert(skip_rem == 0);
    assert(part2[3] == 0xFF && part2[4] == 0xFB);

    /* Non-ID3 MP3 passes through untouched. */
    const uint8_t mp3[10] = {0xFF, 0xFB, 0x50, 0x00, 1, 2, 3, 4, 5, 6};
    assert(hk_tts_strip_id3v2(mp3, sizeof(mp3), &skip_rem) == 0);
    assert(skip_rem == 0);
}

static void test_minimax_sse(void)
{
    static const char sse[] =
        "data: {\"data\":{\"audio\":\"FFfb9000deAD\",\"status\":1},\"extra_info\":{\"audio_length\":123},\"base_resp\":{\"status_code\":0,\"status_msg\":\"success\"}}\n\n"
        "data: {\"data\":{ \"audio\" : \"beef0123456789abcdef\" ,\"status\":1},\"base_resp\":{\"status_code\": 0}}\n\n"
        "data: {\"data\":{\"audio\":\"\",\"status\":2},\"base_resp\":{\"status_code\":0}}\n\n";
    static const uint8_t expected[] = {
        0xFF, 0xFB, 0x90, 0x00, 0xDE, 0xAD,
        0xBE, 0xEF, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF,
    };

    const size_t sse_len = strlen(sse);
    uint8_t out[64];
    hk_minimax_sse_t st;

    /* Single-shot decode. */
    hk_tts_minimax_sse_init(&st);
    size_t n = hk_tts_minimax_sse_feed(&st, (const uint8_t *)sse, sse_len, out, sizeof(out));
    assert(n == sizeof(expected));
    assert(memcmp(out, expected, sizeof(expected)) == 0);
    assert(st.api_error == false);

    /* Byte-by-byte (split "audio":" key and odd hex nibble across reads). */
    hk_tts_minimax_sse_init(&st);
    size_t total = 0;
    for (size_t i = 0; i < sse_len; i++) {
        uint8_t tmp[4];
        size_t w = hk_tts_minimax_sse_feed(&st, (const uint8_t *)(sse + i), 1, tmp, sizeof(tmp));
        assert(total + w <= sizeof(out));
        if (w > 0) {
            memcpy(out + total, tmp, w);
            total += w;
        }
    }
    assert(total == sizeof(expected));
    assert(memcmp(out, expected, sizeof(expected)) == 0);
    assert(st.api_error == false);

    /* Overlapping quote prefix ""audio":" still matches cleanly. */
    static const char overlap[] = "{\"x\":\"\"audio\":\"0a0B\"}";
    hk_tts_minimax_sse_init(&st);
    n = hk_tts_minimax_sse_feed(&st, (const uint8_t *)overlap, strlen(overlap), out, sizeof(out));
    assert(n == 2 && out[0] == 0x0A && out[1] == 0x0B && st.api_error == false);

    /* Non-zero status_code (1004, 2013, -1, 01) sets api_error + captures code & msg. */
    static const char err_1004[] = "{\"base_resp\":{\"status_code\":1004,\"status_msg\":\"login fail\"}}";
    hk_tts_minimax_sse_init(&st);
    assert(hk_tts_minimax_sse_feed(&st, (const uint8_t *)err_1004, strlen(err_1004), out, sizeof(out)) == 0);
    assert(st.api_error == true);
    assert(st.status_code == 1004);
    assert(strcmp(st.status_msg, "login fail") == 0);

    hk_tts_minimax_sse_init(&st);
    for (size_t i = 0; i < strlen(err_1004); i++) {
        (void)hk_tts_minimax_sse_feed(&st, (const uint8_t *)(err_1004 + i), 1, out, sizeof(out));
    }
    assert(st.api_error == true);
    assert(st.status_code == 1004);
    assert(strcmp(st.status_msg, "login fail") == 0);

    static const char err_2013[] = "{\"base_resp\":{\"status_msg\":\"invalid voice_id\",\"status_code\":2013}}";
    hk_tts_minimax_sse_init(&st);
    assert(hk_tts_minimax_sse_feed(&st, (const uint8_t *)err_2013, strlen(err_2013), out, sizeof(out)) == 0);
    assert(st.api_error == true && st.status_code == 2013 && strcmp(st.status_msg, "invalid voice_id") == 0);

    static const char err_neg[] = "{\"base_resp\":{\"status_code\": -1}}";
    hk_tts_minimax_sse_init(&st);
    assert(hk_tts_minimax_sse_feed(&st, (const uint8_t *)err_neg, strlen(err_neg), out, sizeof(out)) == 0);
    assert(st.api_error == true && st.status_code == -1);

    static const char err_01[] = "{\"base_resp\":{\"status_code\":01}}";
    hk_tts_minimax_sse_init(&st);
    assert(hk_tts_minimax_sse_feed(&st, (const uint8_t *)err_01, strlen(err_01), out, sizeof(out)) == 0);
    assert(st.api_error == true && st.status_code == 1);

    /* Output cap guard: never writes past out_cap. */
    uint8_t guarded[4] = {0xAA, 0xAA, 0x55, 0x55};
    static const char cap_json[] = "{\"audio\":\"01020304\"}";
    hk_tts_minimax_sse_init(&st);
    n = hk_tts_minimax_sse_feed(&st, (const uint8_t *)cap_json, strlen(cap_json), guarded, 2);
    assert(n == 2 && guarded[0] == 0x01 && guarded[1] == 0x02);
    assert(guarded[2] == 0x55 && guarded[3] == 0x55);
}

static void test_gemini_audio_and_wav_strip(void)
{
    /* Gemini streaming JSON base64 -> raw PCM bytes (whole + byte-by-byte). */
    static const char gm_json[] =
        "{\"candidates\":[{\"content\":{\"parts\":[{\"inlineData\":{\"mimeType\":\"audio/L16;codec=pcm;rate=24000\","
        "\"data\":\"AAECAwQFZg==\"}}]}}]}";
    static const uint8_t exp_pcm[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 'f'};

    hk_gemini_audio_t st;
    uint8_t out[64];
    hk_tts_gemini_audio_init(&st);
    size_t n = hk_tts_gemini_audio_feed(&st, (const uint8_t *)gm_json, strlen(gm_json), out, sizeof(out));
    assert(n == sizeof(exp_pcm));
    assert(memcmp(out, exp_pcm, sizeof(exp_pcm)) == 0);
    assert(st.api_error == false);

    hk_tts_gemini_audio_init(&st);
    size_t total = 0;
    for (size_t i = 0; i < strlen(gm_json); i++) {
        uint8_t tmp[4];
        size_t w = hk_tts_gemini_audio_feed(&st, (const uint8_t *)(gm_json + i), 1, tmp, sizeof(tmp));
        if (w > 0) {
            memcpy(out + total, tmp, w);
            total += w;
        }
    }
    assert(total == sizeof(exp_pcm));
    assert(memcmp(out, exp_pcm, sizeof(exp_pcm)) == 0);
    assert(st.api_error == false);

    static const char gm_err[] = "{\"error\":{\"code\":403,\"message\":\"API key invalid\"}}";
    hk_tts_gemini_audio_init(&st);
    assert(hk_tts_gemini_audio_feed(&st, (const uint8_t *)gm_err, strlen(gm_err), out, sizeof(out)) == 0);
    assert(st.api_error == true);

    /* Streaming WAV header + WAV stripper (byte-by-byte) + MP3 passthrough. */
    uint8_t wav_stream[50];
    hk_tts_write_stream_wav_header(wav_stream, 24000U, 1U);
    assert(memcmp(wav_stream, "RIFF", 4) == 0 && memcmp(wav_stream + 8, "WAVE", 4) == 0);
    wav_stream[44] = 0x11;
    wav_stream[45] = 0x22;
    wav_stream[46] = 0x33;
    wav_stream[47] = 0x44;
    wav_stream[48] = 0x55;
    wav_stream[49] = 0x66;

    hk_wav_strip_t ws;
    hk_tts_wav_strip_init(&ws);
    total = 0;
    for (size_t i = 0; i < sizeof(wav_stream); i++) {
        uint8_t tmp[16];
        size_t w = hk_tts_wav_strip_feed(&ws, wav_stream + i, 1, tmp, sizeof(tmp));
        if (w > 0) {
            memcpy(out + total, tmp, w);
            total += w;
        }
    }
    assert(total == 6 && out[0] == 0x11 && out[5] == 0x66);

    const uint8_t mp3_bytes[6] = {0xFF, 0xFB, 0x90, 0x00, 0xAA, 0xBB};
    hk_tts_wav_strip_init(&ws);
    n = hk_tts_wav_strip_feed(&ws, mp3_bytes, sizeof(mp3_bytes), out, sizeof(out));
    assert(n == sizeof(mp3_bytes) && memcmp(out, mp3_bytes, sizeof(mp3_bytes)) == 0);
}

int main(void)
{
    test_sanitize();
    test_sentence_split_and_id3();
    test_builders();
    test_minimax_sse();
    test_gemini_audio_and_wav_strip();
    test_ring();
    test_router_state_machine();
    puts("OK");
    return 0;
}
