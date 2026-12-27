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
    char *fish_no_voice = hk_tts_build_fish_body("你好", "");
    assert(fish_no_voice != NULL);
    cJSON *f1 = parse_json(fish_no_voice);
    assert_json_str(f1, "text", "你好");
    assert_json_str(f1, "format", "mp3");
    assert_json_str(f1, "latency", "low");
    assert_json_num(f1, "mp3_bitrate", 64.0);
    assert(fabs(cJSON_GetObjectItem(f1, "temperature")->valuedouble - 0.7) < 1e-6);
    const cJSON *p1 = cJSON_GetObjectItem(f1, "prosody");
    assert(cJSON_IsObject(p1));
    assert(fabs(cJSON_GetObjectItem(p1, "speed")->valuedouble - 1.0) < 1e-6);
    assert(cJSON_GetObjectItem(f1, "reference_id") == NULL);
    cJSON_Delete(f1);
    cJSON_free(fish_no_voice);

    char *fish_ex = hk_tts_build_fish_body_ex("今日好開心", "v99", 115, "cheerful");
    assert(fish_ex != NULL);
    cJSON *fx = parse_json(fish_ex);
    assert_json_str(fx, "text", "[cheerful] 今日好開心");
    assert_json_str(fx, "reference_id", "v99");
    assert_json_str(fx, "latency", "low");
    assert(fabs(cJSON_GetObjectItem(fx, "temperature")->valuedouble - 0.85) < 1e-6);
    assert(fabs(cJSON_GetObjectItem(cJSON_GetObjectItem(fx, "prosody"), "speed")->valuedouble - 1.15) < 1e-6);
    cJSON_Delete(fx);
    cJSON_free(fish_ex);

    char *fish_whisper = hk_tts_build_fish_body_ex("細聲啲", "", 85, "whisper");
    assert(fish_whisper != NULL);
    cJSON *fw = parse_json(fish_whisper);
    assert_json_str(fw, "text", "[whispering] 細聲啲");
    assert(fabs(cJSON_GetObjectItem(fw, "temperature")->valuedouble - 0.6) < 1e-6);
    assert(fabs(cJSON_GetObjectItem(cJSON_GetObjectItem(fw, "prosody"), "speed")->valuedouble - 0.85) < 1e-6);
    cJSON_Delete(fw);
    cJSON_free(fish_whisper);

    char *fish_voice = hk_tts_build_fish_body("食咗飯未", "abc123voice");
    assert(fish_voice != NULL);
    cJSON *f2 = parse_json(fish_voice);
    assert_json_str(f2, "reference_id", "abc123voice");
    cJSON_Delete(f2);
    cJSON_free(fish_voice);

    assert(hk_tts_build_fish_body("", "v") == NULL);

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

    /* Fish without key declines. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_FISH) == 0);
    assert(hk_voice_config_set_tts_key("") == 0);
    assert(p->start("你好") == false);

    /* Azure without key declines. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_AZURE) == 0);
    assert(p->start("你好") == false);

    /* Relay without URL declines. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_RELAY) == 0);
    assert(hk_voice_config_set_tts_url("") == 0);
    assert(p->start("你好") == false);

    /* Configure valid Fish provider. */
    assert(hk_voice_config_set_tts_mode(HK_TTS_FISH) == 0);
    assert(hk_voice_config_set_tts_key("sk-test-dummy-0001") == 0);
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

int main(void)
{
    test_sanitize();
    test_sentence_split_and_id3();
    test_builders();
    test_ring();
    test_router_state_machine();
    puts("OK");
    return 0;
}
