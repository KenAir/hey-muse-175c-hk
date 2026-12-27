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
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hk_stt_format.h"
#include "hk_stt_gemini.h"
#include "hk_voice_config.h"
#include "nvs_flash.h"

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void check_wav_hdr(const uint8_t hdr[HK_STT_WAV_HEADER_BYTES],
                          uint32_t pcm_bytes,
                          uint32_t sample_rate)
{
    assert(memcmp(hdr + 0, "RIFF", 4) == 0);
    assert(read_le32(hdr + 4) == pcm_bytes + 36U);
    assert(memcmp(hdr + 8, "WAVE", 4) == 0);
    assert(memcmp(hdr + 12, "fmt ", 4) == 0);
    assert(read_le32(hdr + 16) == 16U);
    assert(read_le16(hdr + 20) == 1U);
    assert(read_le16(hdr + 22) == 1U);
    assert(read_le32(hdr + 24) == sample_rate);
    assert(read_le32(hdr + 28) == sample_rate * 2U);
    assert(read_le16(hdr + 32) == 2U);
    assert(read_le16(hdr + 34) == 16U);
    assert(memcmp(hdr + 36, "data", 4) == 0);
    assert(read_le32(hdr + 40) == pcm_bytes);
}

static void test_wav_header(void)
{
    uint8_t hdr[HK_STT_WAV_HEADER_BYTES];

    hk_stt_write_wav_header(NULL, 0, HK_STT_SAMPLE_RATE);

    memset(hdr, 0xAA, sizeof(hdr));
    hk_stt_write_wav_header(hdr, 0, HK_STT_SAMPLE_RATE);
    check_wav_hdr(hdr, 0, 16000U);

    hk_stt_write_wav_header(hdr, 32000U, 16000U);
    check_wav_hdr(hdr, 32000U, 16000U);

    hk_stt_write_wav_header(hdr, HK_STT_MAX_PCM_BYTES, HK_STT_SAMPLE_RATE);
    check_wav_hdr(hdr, 480000U, 16000U);
}

static void test_base64(void)
{
    assert(hk_stt_base64_len(0) == 0);
    assert(hk_stt_base64_len(1) == 4);
    assert(hk_stt_base64_len(2) == 4);
    assert(hk_stt_base64_len(3) == 4);
    assert(hk_stt_base64_len(4) == 8);
    assert(hk_stt_base64_len(3000) == 4000);
    assert(hk_stt_base64_len(SIZE_MAX) == 0);

    static const struct {
        const char *in;
        const char *exp;
    } vectors[] = {
        {"", ""},
        {"f", "Zg=="},
        {"fo", "Zm8="},
        {"foo", "Zm9v"},
        {"foob", "Zm9vYg=="},
        {"fooba", "Zm9vYmE="},
        {"foobar", "Zm9vYmFy"},
    };

    char out[32];
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        size_t in_len = strlen(vectors[i].in);
        size_t exp_len = strlen(vectors[i].exp);
        memset(out, 'X', sizeof(out));
        size_t n = hk_stt_base64_encode((const uint8_t *)vectors[i].in, in_len, out, sizeof(out));
        assert(n == exp_len);
        assert(out[n] == '\0');
        assert(strcmp(out, vectors[i].exp) == 0);
    }

    /* Exact out_cap (without room for NUL) succeeds cleanly. */
    char exact[4];
    assert(hk_stt_base64_encode((const uint8_t *)"foo", 3, exact, sizeof(exact)) == 4);
    assert(memcmp(exact, "Zm9v", 4) == 0);

    /* Insufficient out_cap fails cleanly. */
    assert(hk_stt_base64_encode((const uint8_t *)"foo", 3, exact, 3) == 0);
    assert(exact[0] == '\0');

    /* Chunked 3000-byte slice encoding matches single-shot encoding byte-for-byte. */
    const size_t total_len = 6002; /* 2 full 3000-byte slices + 2-byte mod-3 tail */
    uint8_t *raw = (uint8_t *)malloc(total_len);
    assert(raw != NULL);
    for (size_t i = 0; i < total_len; i++) {
        raw[i] = (uint8_t)((i * 37U + 13U) & 0xFFU);
    }

    size_t b64_total = hk_stt_base64_len(total_len);
    char *single = (char *)malloc(b64_total + 1U);
    char *chunked = (char *)malloc(b64_total + 1U);
    char chunk_buf[HK_STT_B64_CHUNK_BYTES];
    assert(single && chunked);

    size_t sn = hk_stt_base64_encode(raw, total_len, single, b64_total + 1U);
    assert(sn == b64_total);

    size_t off = 0;
    size_t out_off = 0;
    while (off < total_len) {
        size_t slice = total_len - off;
        if (slice > HK_STT_B64_RAW_SLICE) {
            slice = HK_STT_B64_RAW_SLICE;
        }
        size_t cn = hk_stt_base64_encode(raw + off, slice, chunk_buf, sizeof(chunk_buf));
        assert(cn > 0);
        memcpy(chunked + out_off, chunk_buf, cn);
        out_off += cn;
        off += slice;
    }
    chunked[out_off] = '\0';
    assert(out_off == sn);
    assert(memcmp(single, chunked, sn) == 0);

    free(raw);
    free(single);
    free(chunked);
}

static void test_url_builder(void)
{
    char url[256];

    assert(hk_stt_build_gemini_url("gemini-2.5-flash-lite", url, sizeof(url)) == true);
    assert(strcmp(url,
                  "https://generativelanguage.googleapis.com/v1beta/models/"
                  "gemini-2.5-flash-lite:generateContent") == 0);

    assert(hk_stt_build_gemini_url("gemini-2.0.flash_001", url, sizeof(url)) == true);

    static const char *const bad_models[] = {
        NULL,
        "",
        ".",
        "..",
        ".hidden",
        "gemini..flash",
        "gemini/flash",
        "gemini?key=abc",
        "gemini#frag",
        "gemini flash",
        "gemini\nflash",
        "gemini:other",
        "gemini%2fflash",
        /* 49 chars (> HK_MODEL_MAX == 48) */
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    };
    for (size_t i = 0; i < sizeof(bad_models) / sizeof(bad_models[0]); i++) {
        assert(hk_stt_build_gemini_url(bad_models[i], url, sizeof(url)) == false);
        assert(url[0] == '\0');
    }

    /* Exact length 48 is accepted. */
    assert(hk_stt_build_gemini_url("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                                   url, sizeof(url)) == true);

    /* Truncated output buffer rejected cleanly. */
    char small[40];
    assert(hk_stt_build_gemini_url("gemini-2.5-flash-lite", small, sizeof(small)) == false);
    assert(small[0] == '\0');
}

static void test_parse_response(void)
{
    char out[256];

    const char *valid_hk =
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"  聽日香港天氣點呀？\\n\"}]},"
        "\"finishReason\":\"STOP\"}]}";
    assert(hk_stt_parse_gemini_response(valid_hk, out, sizeof(out)) == true);
    assert(strcmp(out, "聽日香港天氣點呀？") == 0);

    /* Multi-part concatenation skips thought and non-text parts. */
    const char *multipart =
        "{\"candidates\":[{\"content\":{\"parts\":["
        "{\"thought\":true,\"text\":\"internal reasoning\"},"
        "{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"AA==\"}},"
        "{\"text\":\"  \\t\"},"
        "{\"text\":\"聽日\"},"
        "{\"text\":\"落唔落雨呀？\\r\\n\"}"
        "]}}]}";
    assert(hk_stt_parse_gemini_response(multipart, out, sizeof(out)) == true);
    assert(strcmp(out, "聽日落唔落雨呀？") == 0);

    /* Valid JSON with trailing ASCII whitespace succeeds. */
    const char *ws_tail = "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"hi\"}]}}]}  \r\n";
    assert(hk_stt_parse_gemini_response(ws_tail, out, sizeof(out)) == true);
    assert(strcmp(out, "hi") == 0);

    /* Exact-cap fit with surrounding whitespace beyond cap succeeds. */
    char exact[7]; /* 6 bytes for "你好" + NUL */
    const char *ws_wrap = "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"   你好   \"}]}}]}";
    assert(hk_stt_parse_gemini_response(ws_wrap, exact, sizeof(exact)) == true);
    assert(strcmp(exact, "你好") == 0);

    /* Overflow (trimmed length >= cap) fails cleanly. */
    char tiny[6];
    assert(hk_stt_parse_gemini_response(ws_wrap, tiny, sizeof(tiny)) == false);
    assert(tiny[0] == '\0');

    static const char *const bad_json[] = {
        NULL,
        "",
        "{malformed",
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"hi\"}]}}]}garbage",
        "[]",
        "{}",
        "{\"error\":{\"code\":400,\"message\":\"bad request\"}}",
        "{\"promptFeedback\":{\"blockReason\":\"SAFETY\"}}",
        "{\"candidates\":[]}",
        "{\"candidates\":[{\"finishReason\":\"SAFETY\"}]}",
        "{\"candidates\":[{\"finishReason\":\"SAFETY\",\"content\":{\"parts\":[{\"text\":\"no\"}]}}]}",
        "{\"candidates\":[{\"content\":{\"parts\":[]}}]}",
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"\"}]}}]}",
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"  \\r\\n\\t  \"}]}}]}",
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":123}]}}]}",
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":null}]}}]}",
        "{\"candidates\":[{\"content\":{\"parts\":[{\"thought\":true,\"text\":\"only\"}]}}]}",
    };
    for (size_t i = 0; i < sizeof(bad_json) / sizeof(bad_json[0]); i++) {
        assert(hk_stt_parse_gemini_response(bad_json[i], out, sizeof(out)) == false);
        assert(out[0] == '\0');
    }

    /* Local AI OpenAI-compatible STT: chat/completions detection & response parsing. */
    assert(hk_stt_url_is_chat_completions("http://192.168.1.100:8080/v1/chat/completions") == true);
    assert(hk_stt_url_is_chat_completions("http://192.168.1.100:1234/v1/CHAT/COMPLETIONS") == true);
    assert(hk_stt_url_is_chat_completions("http://192.168.1.100:8000/v1/audio/transcriptions") == false);
    assert(hk_stt_url_is_chat_completions(NULL) == false);

    assert(hk_stt_parse_openai_response("{\"text\":\"  搭九巴去旺角  \\n\"}", out, sizeof(out)) == true);
    assert(strcmp(out, "搭九巴去旺角") == 0);
    assert(hk_stt_parse_openai_response(
               "{\"choices\":[{\"message\":{\"content\":\"<think>內心思考</think>  聽日天氣點呀？ \"}}]}",
               out, sizeof(out)) == true);
    assert(strcmp(out, "聽日天氣點呀？") == 0);
    assert(hk_stt_parse_openai_response("{\"error\":{\"message\":\"bad\"}}", out, sizeof(out)) == false);
    assert(hk_stt_parse_openai_response("{\"text\":\"   \"}", out, sizeof(out)) == false);
}

static void test_provider_state_machine(void)
{
    assert(nvs_flash_init() == 0);
    assert(hk_voice_config_init() == 0);
    hk_stt_host_reset();

    const muse_stt_provider_t *p = hk_stt_get_provider();
    assert(p && p->enabled && p->begin && p->audio && p->finish &&
           p->state && p->take_text && p->cancel);
    assert(p->state() == MUSE_STT_IDLE);

    /* Default config has empty stt_key -> disabled. */
    assert(hk_voice_config_set_stt_mode(HK_STT_GEMINI) == 0);
    assert(hk_voice_config_set_stt_key("") == 0);
    assert(p->enabled() == false);
    assert(p->begin() == false);
    assert(p->state() == MUSE_STT_IDLE);

    /* HK_STT_MUSE disables provider even when key is present. */
    assert(hk_voice_config_set_stt_mode(HK_STT_MUSE) == 0);
    assert(hk_voice_config_set_stt_key("gem-test-dummy-0001") == 0);
    assert(p->enabled() == false);
    assert(p->begin() == false);
    assert(p->state() == MUSE_STT_IDLE);

    /* Local AI STT works with private LAN URL even without an API key. */
    assert(hk_voice_config_set_stt_mode(HK_STT_LOCAL) == 0);
    assert(hk_voice_config_set_stt_key("") == 0);
    assert(hk_voice_config_set_stt_url("") == 0);
    assert(p->enabled() == false);
    assert(hk_voice_config_set_stt_url("http://192.168.1.100:8080/v1/chat/completions") == 0);
    assert(p->enabled() == true);

    /* Enable Gemini with invalid model -> disabled. */
    assert(hk_voice_config_set_stt_mode(HK_STT_GEMINI) == 0);
    assert(hk_voice_config_set_stt_key("gem-test-dummy-0001") == 0);
    assert(hk_voice_config_set_stt_model("../evil") == 0);
    assert(p->enabled() == false);
    assert(p->begin() == false);

    /* Valid Gemini config -> enabled. */
    assert(hk_voice_config_set_stt_model("gemini-2.5-flash-lite") == 0);
    assert(p->enabled() == true);

    /* Finish with 0 frames returns false and returns to IDLE. */
    assert(p->begin() == true);
    assert(p->state() == MUSE_STT_RECORDING);
    assert(p->finish() == false);
    assert(p->state() == MUSE_STT_IDLE);
    assert(hk_stt_host_dispatch_count() == 0);

    /* Record short clip, verify WAV header and transcript consume-once flow. */
    assert(p->begin() == true);
    int16_t pcm[4] = {100, -100, 1234, -5678};
    p->audio(pcm, 4);
    assert(p->finish() == true);
    assert(p->state() == MUSE_STT_RUNNING);
    uint32_t g1 = hk_stt_host_last_gen();
    assert(g1 != 0);
    assert(hk_stt_host_last_wav_len() == HK_STT_WAV_HEADER_BYTES + 8U);
    check_wav_hdr(hk_stt_host_wav_buf(), 8U, HK_STT_SAMPLE_RATE);
    assert(memcmp(hk_stt_host_wav_buf() + HK_STT_WAV_HEADER_BYTES, pcm, sizeof(pcm)) == 0);

    char txt[128];
    assert(p->take_text(txt, sizeof(txt)) == 0);

    const char *resp1 =
        "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"聽日香港天氣點呀？\\n\"}]}}]}";
    assert(hk_stt_host_finish_req(g1, resp1) == true);
    assert(p->state() == MUSE_STT_DONE);
    size_t tn = p->take_text(txt, sizeof(txt));
    assert(tn == strlen("聽日香港天氣點呀？"));
    assert(strcmp(txt, "聽日香港天氣點呀？") == 0);
    assert(p->state() == MUSE_STT_IDLE);
    assert(p->take_text(txt, sizeof(txt)) == 0);

    /* Small take_text() buffer must not split a UTF-8 codepoint. */
    assert(p->begin() == true);
    p->audio(pcm, 2);
    assert(p->finish() == true);
    uint32_t g2 = hk_stt_host_last_gen();
    assert(g2 != g1);
    assert(hk_stt_host_finish_req(
               g2, "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"你好\"}]}}]}") == true);
    char small_txt[5];
    assert(p->take_text(small_txt, sizeof(small_txt)) == 3);
    assert(strcmp(small_txt, "你") == 0);
    assert(p->state() == MUSE_STT_IDLE);

    /* Cancel prevents stale finish and take_text from publishing old turn. */
    assert(p->begin() == true);
    p->audio(pcm, 2);
    assert(p->finish() == true);
    uint32_t g3 = hk_stt_host_last_gen();
    p->cancel();
    assert(p->state() == MUSE_STT_IDLE);
    assert(hk_stt_host_finish_req(g3, resp1) == false);
    assert(p->state() == MUSE_STT_IDLE);
    assert(p->take_text(txt, sizeof(txt)) == 0);

    /* Direct publish_text_if_gen() CAS rejection after cancel and across new turn. */
    assert(hk_stt_host_publish_text(g3, "stale") == false);
    assert(p->state() == MUSE_STT_IDLE);
    assert(hk_stt_host_text_len() == 0);
    assert(p->take_text(txt, sizeof(txt)) == 0);

    assert(p->begin() == true);
    p->audio(pcm, 2);
    assert(p->finish() == true);
    uint32_t g3_live = hk_stt_host_last_gen();
    assert(g3_live != g3);
    assert(hk_stt_host_publish_text(g3, "stale2") == false);
    assert(p->state() == MUSE_STT_RUNNING);
    assert(hk_stt_host_text_len() == 0);
    assert(hk_stt_host_publish_text(g3_live, "新鮮文字") == true);
    assert(p->state() == MUSE_STT_DONE);
    assert(p->take_text(txt, sizeof(txt)) == strlen("新鮮文字"));
    assert(strcmp(txt, "新鮮文字") == 0);
    assert(p->state() == MUSE_STT_IDLE);
    assert(hk_stt_host_text_len() == 0);

    /* Malformed response / transport failure transition to FAILED. */
    assert(p->begin() == true);
    p->audio(pcm, 2);
    assert(p->finish() == true);
    uint32_t g4 = hk_stt_host_last_gen();
    assert(hk_stt_host_finish_req(g4, "{bad") == false);
    assert(p->state() == MUSE_STT_FAILED);
    assert(p->take_text(txt, sizeof(txt)) == 0);

    assert(p->begin() == true);
    p->audio(pcm, 2);
    assert(p->finish() == true);
    uint32_t g5 = hk_stt_host_last_gen();
    assert(hk_stt_host_fail_req(g5) == true);
    assert(p->state() == MUSE_STT_FAILED);

    /* Verify 15 s PCM cap (480,000 bytes) with no overflow on extra audio. */
    const size_t chunk_frames = 16000; /* 1 s per push */
    int16_t *sec_pcm = (int16_t *)calloc(chunk_frames, sizeof(int16_t));
    assert(sec_pcm != NULL);
    sec_pcm[0] = 777;
    assert(p->begin() == true);
    for (int s = 0; s < 17; s++) {
        p->audio(sec_pcm, chunk_frames);
    }
    /* Guard SIZE_MAX frame overflow cleanly as well. */
    p->audio(sec_pcm, SIZE_MAX);
    free(sec_pcm);

    assert(p->finish() == true);
    assert(hk_stt_host_last_wav_len() == HK_STT_WAV_HEADER_BYTES + HK_STT_MAX_PCM_BYTES);
    check_wav_hdr(hk_stt_host_wav_buf(), HK_STT_MAX_PCM_BYTES, HK_STT_SAMPLE_RATE);
    int16_t first_sample = 0;
    memcpy(&first_sample, hk_stt_host_wav_buf() + HK_STT_WAV_HEADER_BYTES, sizeof(first_sample));
    assert(first_sample == 777);
    p->cancel();
    assert(p->state() == MUSE_STT_IDLE);
}

int main(void)
{
    test_wav_header();
    test_base64();
    test_url_builder();
    test_parse_response();
    test_provider_state_machine();
    puts("OK");
    return 0;
}
