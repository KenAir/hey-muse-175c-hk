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

#include "hk_console.h"
#include "hk_voice_config.h"
#include "hk_voice_presets.h"
#include "nvs.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static char s_captured[2048];
static size_t s_captured_len;
static bool s_write_ok = true;

static int s_lang_cb_calls;
static bool s_lang_cb_val;
static bool s_lang_cb_seen_in_get;

static bool s_speak_ret = true;
static int s_speak_calls;

static bool capture_write(const void *buf, size_t n)
{
    if (!s_write_ok) {
        return false;
    }
    if (s_captured_len + n >= sizeof(s_captured)) {
        return false;
    }
    memcpy(s_captured + s_captured_len, buf, n);
    s_captured_len += n;
    s_captured[s_captured_len] = '\0';
    return true;
}

static void on_lang_change(bool zh_hk)
{
    hk_voice_cfg_t cfg;
    hk_voice_config_get(&cfg); /* verifies callback runs outside mutex */
    s_lang_cb_calls++;
    s_lang_cb_val = zh_hk;
    s_lang_cb_seen_in_get = cfg.ui_zh_hk;
}

static bool on_test_speak(void)
{
    s_speak_calls++;
    return s_speak_ret;
}

static void reset_capture(void)
{
    s_captured[0] = '\0';
    s_captured_len = 0;
    s_write_ok = true;
}

static void test_defaults_and_roundtrip(void)
{
    hk_fake_nvs_reset();
    hk_voice_config_set_lang_cb(on_lang_change);
    s_lang_cb_calls = 0;

    assert(hk_voice_config_init() == ESP_OK);
    hk_voice_cfg_t cfg;
    hk_voice_config_get(&cfg);

    assert(cfg.ui_zh_hk == true);
    assert(cfg.stt_mode == HK_STT_MUSE);
    assert(strcmp(cfg.stt_model, HK_STT_DEFAULT_MODEL) == 0);
    assert(cfg.stt_key[0] == '\0');
    assert(cfg.stt_url[0] == '\0');
    assert(cfg.tts_mode == HK_TTS_GEMINI);
    assert(strcmp(cfg.tts_model, HK_GEMINI_TTS_DEFAULT_MODEL) == 0);
    assert(strcmp(cfg.tts_voice, HK_GEMINI_TTS_DEFAULT_VOICE) == 0);
    assert(strcmp(cfg.tts_region, HK_AZURE_DEFAULT_REGION) == 0);
    assert(cfg.tts_key[0] == '\0');
    assert(cfg.tts_url[0] == '\0');
    assert(cfg.tts_speed == HK_TTS_SPEED_DEFAULT);
    assert(cfg.tts_pitch == HK_TTS_PITCH_DEFAULT);
    assert(strcmp(cfg.tts_tone, HK_TTS_DEFAULT_TONE) == 0);
    assert(cfg.cantonese_hint == true);
    assert(hk_fake_nvs_commit_count() == 0);

    assert(hk_voice_config_set_ui_zh_hk(false) == ESP_OK);
    assert(s_lang_cb_calls == 1 && s_lang_cb_val == false && s_lang_cb_seen_in_get == false);
    assert(hk_voice_config_set_stt_mode(HK_STT_LOCAL) == ESP_OK);
    assert(hk_voice_config_set_stt_key("demo_stt_alpha_9911") == ESP_OK);
    assert(hk_voice_config_set_stt_model("gemini-2.5-flash") == ESP_OK);
    assert(hk_voice_config_set_stt_url("http://192.168.1.50:8080/v1/chat/completions") == ESP_OK);
    assert(hk_voice_config_set_tts_mode(HK_TTS_RELAY) == ESP_OK);
    assert(hk_voice_config_set_tts_key("demo_tts_beta_8822") == ESP_OK);
    assert(hk_voice_config_set_tts_model("tts-1-hd") == ESP_OK);
    assert(hk_voice_config_set_tts_voice("zh-HK-WanLungNeural") == ESP_OK);
    assert(hk_voice_config_set_tts_region("eastus") == ESP_OK);
    assert(hk_voice_config_set_tts_url("http://192.168.1.50:8080/tts") == ESP_OK);
    assert(hk_voice_config_set_tts_speed(115) == ESP_OK);
    assert(hk_voice_config_set_tts_pitch(-10) == ESP_OK);
    assert(hk_voice_config_set_tts_tone("gentle") == ESP_OK);
    assert(hk_voice_config_set_hint(false) == ESP_OK);
    assert(hk_fake_nvs_commit_count() == 15);

    /* Simulate reboot: re-init reads all committed fields from fake NVS. */
    assert(hk_voice_config_init() == ESP_OK);
    hk_voice_config_get(&cfg);
    assert(cfg.ui_zh_hk == false);
    assert(cfg.stt_mode == HK_STT_LOCAL);
    assert(strcmp(cfg.stt_key, "demo_stt_alpha_9911") == 0);
    assert(strcmp(cfg.stt_model, "gemini-2.5-flash") == 0);
    assert(strcmp(cfg.stt_url, "http://192.168.1.50:8080/v1/chat/completions") == 0);
    assert(cfg.tts_mode == HK_TTS_RELAY);
    assert(strcmp(cfg.tts_key, "demo_tts_beta_8822") == 0);
    assert(strcmp(cfg.tts_model, "tts-1-hd") == 0);
    assert(strcmp(cfg.tts_voice, "zh-HK-WanLungNeural") == 0);
    assert(strcmp(cfg.tts_region, "eastus") == 0);
    assert(strcmp(cfg.tts_url, "http://192.168.1.50:8080/tts") == 0);
    assert(cfg.tts_speed == 115);
    assert(cfg.tts_pitch == -10);
    assert(strcmp(cfg.tts_tone, "gentle") == 0);
    assert(cfg.cantonese_hint == false);

    /* Bounds checking for speed, pitch, and tone. */
    assert(hk_voice_config_set_tts_speed(69) == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_tts_speed(141) == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_tts_pitch(-16) == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_tts_pitch(16) == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_tts_tone("angry") == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_tts_tone(NULL) == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_tts_speed(70) == ESP_OK);
    assert(hk_voice_config_set_tts_speed(140) == ESP_OK);
    assert(hk_voice_config_set_tts_pitch(15) == ESP_OK);
    assert(hk_voice_config_set_tts_pitch(-15) == ESP_OK);

    /* Clearing keys & URL persists across reboot. */
    assert(hk_voice_config_set_stt_key("") == ESP_OK);
    assert(hk_voice_config_set_tts_key("") == ESP_OK);
    assert(hk_voice_config_set_tts_url("") == ESP_OK);
    assert(hk_voice_config_init() == ESP_OK);
    hk_voice_config_get(&cfg);
    assert(cfg.stt_key[0] == '\0');
    assert(cfg.tts_key[0] == '\0');
    assert(cfg.tts_url[0] == '\0');
}

static void test_nvs_failure_and_corrupt_seed(void)
{
    hk_fake_nvs_reset();
    hk_voice_config_set_lang_cb(on_lang_change);
    s_lang_cb_calls = 0;
    assert(hk_voice_config_init() == ESP_OK);

    hk_fake_nvs_set_fail_commit(ESP_FAIL);
    assert(hk_voice_config_set_ui_zh_hk(false) == ESP_FAIL);
    assert(hk_voice_config_set_tts_mode(HK_TTS_AZURE) == ESP_FAIL);
    assert(hk_voice_config_set_stt_key("should_not_stick") == ESP_FAIL);
    assert(s_lang_cb_calls == 0);
    hk_fake_nvs_set_fail_commit(ESP_OK);

    hk_voice_cfg_t cfg;
    hk_voice_config_get(&cfg);
    assert(cfg.ui_zh_hk == true);
    assert(cfg.tts_mode == HK_TTS_GEMINI);
    assert(cfg.stt_key[0] == '\0');

    /* Corrupt NVS values are rejected in favor of safe defaults. */
    hk_fake_nvs_reset();
    hk_fake_nvs_seed_u8("hk_voice", "stt_mode", 77);
    hk_fake_nvs_seed_u8("hk_voice", "tts_mode", 99);
    hk_fake_nvs_seed_str("hk_voice", "stt_key", "bad\r\nX-Evil: 1");
    hk_fake_nvs_seed_str("hk_voice", "stt_model", "");
    hk_fake_nvs_seed_str("hk_voice", "stt_url", "http://evil.com/stt");
    hk_fake_nvs_seed_str("hk_voice", "tts_region", "../bad");
    hk_fake_nvs_seed_str("hk_voice", "tts_url", "http://evil.com/tts");
    hk_fake_nvs_seed_u8("hk_voice", "tts_spd", 200);
    hk_fake_nvs_seed_u8("hk_voice", "tts_pit", 50);
    hk_fake_nvs_seed_str("hk_voice", "tts_ton", "sarcastic");
    assert(hk_voice_config_init() == ESP_OK);
    hk_voice_config_get(&cfg);
    assert(cfg.stt_mode == HK_STT_MUSE);
    assert(cfg.tts_mode == HK_TTS_GEMINI);
    assert(cfg.stt_key[0] == '\0');
    assert(strcmp(cfg.stt_model, HK_STT_DEFAULT_MODEL) == 0);
    assert(cfg.stt_url[0] == '\0');
    assert(strcmp(cfg.tts_region, HK_AZURE_DEFAULT_REGION) == 0);
    assert(cfg.tts_url[0] == '\0');
    assert(cfg.tts_speed == HK_TTS_SPEED_DEFAULT);
    assert(cfg.tts_pitch == HK_TTS_PITCH_DEFAULT);
    assert(strcmp(cfg.tts_tone, HK_TTS_DEFAULT_TONE) == 0);
}

static void test_url_allowlist_and_tokens(void)
{
    assert(hk_voice_url_allowed(""));
    assert(hk_voice_url_allowed("https://relay.example.com/tts"));
    assert(hk_voice_url_allowed("https://relay.example.com:8443/v1/audio/speech?fmt=mp3"));
    assert(hk_voice_url_allowed("https://[::1]:8443/tts"));
    assert(hk_voice_url_allowed("http://192.168.1.50:8080/tts"));
    assert(hk_voice_url_allowed("http://10.0.0.1/tts"));
    assert(hk_voice_url_allowed("http://10.255.255.254:1234/a?b=c"));
    assert(hk_voice_url_allowed("http://172.16.0.1/tts"));
    assert(hk_voice_url_allowed("http://172.31.255.254:80/tts"));
    assert(hk_voice_url_allowed("http://127.0.0.1:8080/tts"));

    assert(!hk_voice_url_allowed(NULL));
    assert(!hk_voice_url_allowed("http://evil.com/tts"));
    assert(!hk_voice_url_allowed("http://172.15.255.255/tts"));
    assert(!hk_voice_url_allowed("http://172.32.0.1/tts"));
    assert(!hk_voice_url_allowed("http://127.0.0.2/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1@evil.com/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1:80@evil.com/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1.evil.com/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1\\@evil.com/tts"));
    assert(!hk_voice_url_allowed("http://010.0.0.1/tts"));
    assert(!hk_voice_url_allowed("http://0192.168.1.1/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1:0/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1:65536/tts"));
    assert(!hk_voice_url_allowed("http://192.168.1.1:abc/tts"));
    assert(!hk_voice_url_allowed("http://10.evil.com/tts"));
    assert(!hk_voice_url_allowed("https://a\r\nb"));
    assert(!hk_voice_url_allowed("https://relay.example.com/a b"));
    assert(!hk_voice_url_allowed("https://relay.example.com/a\tb"));
    assert(!hk_voice_url_allowed("https://"));
    assert(!hk_voice_url_allowed("https:///path"));
    assert(!hk_voice_url_allowed("https://user:pass@relay.example.com/tts"));
    assert(!hk_voice_url_allowed("https://relay.example.com:0/tts"));
    assert(!hk_voice_url_allowed("https://relay.example.com:70000/tts"));
    assert(!hk_voice_url_allowed("ftp://192.168.1.1/tts"));

    char too_long[HK_URL_MAX + 2];
    memset(too_long, 'a', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';
    memcpy(too_long, "https://", 8);
    assert(!hk_voice_url_allowed(too_long));

    assert(hk_voice_token_safe("", HK_KEY_MAX));
    assert(hk_voice_token_safe("demo_token_ok_123", HK_KEY_MAX));
    assert(hk_voice_token_safe("1234", 4));
    assert(!hk_voice_token_safe("12345", 4));
    assert(!hk_voice_token_safe(NULL, HK_KEY_MAX));
    assert(!hk_voice_token_safe("dummy_key\r\nX-Evil: 1", HK_KEY_MAX));
    assert(!hk_voice_token_safe("line1\nline2", HK_KEY_MAX));
    assert(!hk_voice_token_safe("tab\there", HK_KEY_MAX));
    assert(!hk_voice_token_safe("ctrl\x01char", HK_KEY_MAX));
    assert(!hk_voice_token_safe("del\x7f" "char", HK_KEY_MAX));
}

static void test_console_commands_and_status(void)
{
    const char *stt_secret = "SUPER_SECRET_STT_VAL_9911";
    const char *tts_secret = "SUPER_SECRET_TTS_VAL_8822";
    const char *res = "untouched";

    hk_fake_nvs_reset();
    assert(hk_voice_config_init() == ESP_OK);
    hk_console_set_write_cb(capture_write);
    hk_console_set_test_speak_cb(NULL);

    /* Unhandled command leaves *res_out untouched. */
    assert(!hk_console_command("wifi.status", NULL, &res));
    assert(strcmp(res, "untouched") == 0);

    assert(hk_console_command("ui_lang", "en", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("ui_lang", "fr", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("ui_lang", "zh_hk", &res) && strcmp(res, "ok") == 0);

    assert(hk_console_command("voice.stt", "muse", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.stt", "local", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.stt_url", "http://192.168.1.100:8080/v1/chat/completions", &res) &&
           strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.stt_url", "http://evil.com/stt", &res) &&
           strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.stt_url", "", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.stt", "bad", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.stt", "gemini", &res) && strcmp(res, "ok") == 0);

    assert(hk_console_command("voice.stt_key", stt_secret, &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.stt_key", "bad\r\nX-Evil: 1", &res) &&
           strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.stt_key", NULL, &res) && strcmp(res, "error: bad value") == 0);

    assert(hk_console_command("voice.stt_model", "", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.stt_model", "gemini-2.5-flash-lite", &res) &&
           strcmp(res, "ok") == 0);

    assert(hk_console_command("voice.tts", "azure", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts", "invalid", &res) && strcmp(res, "error: bad value") == 0);

    hk_voice_cfg_t cfg;
    hk_voice_config_get(&cfg);
    assert(cfg.tts_mode == HK_TTS_AZURE); /* invalid value did not corrupt config */
    assert(strcmp(cfg.stt_key, stt_secret) == 0);

    assert(hk_console_command("voice.tts", "relay", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts", "off", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts", "fish", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts", "gemini", &res) && strcmp(res, "ok") == 0);

    assert(hk_console_command("voice.tts_key", tts_secret, &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_model", "gemini-2.5-flash-preview-tts", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_voice", "voice\"with\\esc", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_region", "us-east-1", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_region", "", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_region", "EastAsia", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "east/asia", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "east.asia", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "east?asia", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "east asia", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "east\r\nasia", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "1234567890123456789012345", &res) &&
           strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_region", "eastasia", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_url", "https://relay.example.com/tts", &res) &&
           strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_url", "http://evil.com/tts", &res) &&
           strcmp(res, "error: bad value") == 0);
    hk_voice_config_get(&cfg);
    assert(strcmp(cfg.tts_url, "https://relay.example.com/tts") == 0);

    assert(hk_console_command("voice.tts_speed", "110", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_speed", "69", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_speed", "141", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_speed", "-100", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_speed", "100x", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_speed", NULL, &res) && strcmp(res, "error: bad value") == 0);

    assert(hk_console_command("voice.tts_pitch", "+10", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_pitch", "-10", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_pitch", "0", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_pitch", "+16", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_pitch", "-16", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_pitch", "abc", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_pitch", NULL, &res) && strcmp(res, "error: bad value") == 0);

    assert(hk_console_command("voice.tts_tone", "cheerful", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_tone", "excited", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_tone", "gentle", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_tone", "whisper", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_tone", "angry", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_tone", NULL, &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.tts_tone", "neutral", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_speed", "100", &res) && strcmp(res, "ok") == 0);

    assert(hk_console_command("voice.hint", "0", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.hint", "2", &res) && strcmp(res, "error: bad value") == 0);
    assert(hk_console_command("voice.hint", "1", &res) && strcmp(res, "ok") == 0);

    /* voice.test callback states. */
    assert(hk_console_command("voice.test", NULL, &res) &&
           strcmp(res, "error: test speak unavailable") == 0);
    hk_console_set_test_speak_cb(on_test_speak);
    s_speak_ret = true;
    assert(hk_console_command("voice.test", NULL, &res) && strcmp(res, "ok") == 0);
    assert(s_speak_calls == 1);
    s_speak_ret = false;
    assert(hk_console_command("voice.test", NULL, &res) &&
           strcmp(res, "error: busy or not ready") == 0);
    assert(s_speak_calls == 2);

    /* voice.status output must never contain either secret. */
    reset_capture();
    assert(hk_console_command("voice.status", NULL, &res) && strcmp(res, "ok") == 0);
    assert(strncmp(s_captured, "@voice {", 8) == 0);
    assert(s_captured_len > 10 && s_captured[s_captured_len - 1] == '\n');
    assert(strstr(s_captured, stt_secret) == NULL);
    assert(strstr(s_captured, tts_secret) == NULL);
    assert(strstr(s_captured, "\"stt_key_set\":true") != NULL);
    assert(strstr(s_captured, "\"tts_key_set\":true") != NULL);

    /* Emit the formatted status line for Python json.loads() verification. */
    fputs(s_captured, stdout);

    /* Console write failure reports error cleanly. */
    reset_capture();
    s_write_ok = false;
    assert(hk_console_command("voice.status", NULL, &res) &&
           strcmp(res, "error: console write failed") == 0);

    /* Clearing keys flips booleans to false. */
    assert(hk_console_command("voice.stt_key", "", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_key", "", &res) && strcmp(res, "ok") == 0);
    reset_capture();
    assert(hk_console_command("voice.status", NULL, &res) && strcmp(res, "ok") == 0);
    assert(strstr(s_captured, "\"stt_key_set\":false") != NULL);
    assert(strstr(s_captured, "\"tts_key_set\":false") != NULL);

    /* Long URL + voice exceeds USB Serial/JTAG 256-byte single-call TX ring. */
    char long_url[HK_URL_MAX + 1];
    memcpy(long_url, "https://relay.example.com/", 26);
    memset(long_url + 26, 'a', HK_URL_MAX - 26);
    long_url[HK_URL_MAX] = '\0';
    assert(hk_console_command("voice.tts_url", long_url, &res) && strcmp(res, "ok") == 0);
    reset_capture();
    assert(hk_console_command("voice.status", NULL, &res) && strcmp(res, "ok") == 0);
    assert(s_captured_len > 400 && s_captured[s_captured_len - 1] == '\n');
    assert(hk_console_command("voice.tts_url", "https://relay.example.com/tts", &res) &&
           strcmp(res, "ok") == 0);

    /* Tiny output buffer does not overflow. */
    char tiny[12];
    memset(tiny, 'X', sizeof(tiny));
    hk_voice_config_get(&cfg);
    hk_console_format_status(&cfg, tiny, sizeof(tiny));
    assert(tiny[sizeof(tiny) - 1] == '\0');
}

static void test_minimax_and_long_key(void)
{
    const char *res = "untouched";
    hk_fake_nvs_reset();
    assert(hk_voice_config_init() == ESP_OK);
    hk_console_set_write_cb(capture_write);

    assert(hk_console_command("voice.tts", "minimax", &res) && strcmp(res, "ok") == 0);
    hk_voice_cfg_t cfg;
    hk_voice_config_get(&cfg);
    assert(cfg.tts_mode == HK_TTS_MINIMAX);

    hk_voice_summary_t sum;
    hk_voice_config_get_summary(&sum);
    assert(sum.tts_mode == HK_TTS_MINIMAX);
    assert(sum.tts_ready == false);

    /* 350-char MiniMax Global JWT / sk-api-... key roundtrips through NVS. */
    char long_key[351];
    memcpy(long_key, "sk-api-", 7);
    for (size_t i = 7; i < 350; i++) {
        static const char alpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";
        long_key[i] = alpha[i % (sizeof(alpha) - 1)];
    }
    long_key[350] = '\0';

    assert(hk_console_command("voice.tts_key", long_key, &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.stt_key", long_key, &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_voice", "Cantonese_ProfessionalHost（F）", &res) && strcmp(res, "ok") == 0);
    assert(hk_console_command("voice.tts_tone", "excited", &res) && strcmp(res, "ok") == 0);
    hk_voice_config_get_summary(&sum);
    assert(sum.tts_ready == true);
    assert(sum.stt_key_set == true);
    assert(strcmp(sum.tts_voice, HK_MINIMAX_VOICE_HOST_F) == 0);
    assert(strcmp(sum.tts_tone, "excited") == 0);

    /* Oversize key (HK_KEY_MAX + 1) is rejected cleanly. */
    char too_long_key[HK_KEY_MAX + 2];
    memset(too_long_key, 'K', sizeof(too_long_key) - 1);
    too_long_key[sizeof(too_long_key) - 1] = '\0';
    assert(hk_voice_config_set_tts_key(too_long_key) == ESP_ERR_INVALID_ARG);
    assert(hk_voice_config_set_stt_key(too_long_key) == ESP_ERR_INVALID_ARG);

    /* Simulate reboot: NVS reload preserves minimax mode and both 350-char keys. */
    assert(hk_voice_config_init() == ESP_OK);
    hk_voice_config_get(&cfg);
    assert(cfg.tts_mode == HK_TTS_MINIMAX);
    assert(strcmp(cfg.tts_key, long_key) == 0);
    assert(strcmp(cfg.stt_key, long_key) == 0);

    /* @voice status reports minimax and key_set booleans without leaking keys. */
    reset_capture();
    assert(hk_console_command("voice.status", NULL, &res) && strcmp(res, "ok") == 0);
    assert(strstr(s_captured, "\"tts\":\"minimax\"") != NULL);
    assert(strstr(s_captured, "\"tts_key_set\":true") != NULL);
    assert(strstr(s_captured, "\"stt_key_set\":true") != NULL);
    assert(strstr(s_captured, long_key) == NULL);
    assert(strstr(s_captured, "sk-api-") == NULL);
}

int main(void)
{
    test_defaults_and_roundtrip();
    test_nvs_failure_and_corrupt_seed();
    test_url_allowlist_and_tokens();
    test_console_commands_and_status();
    test_minimax_and_long_key();
    return 0;
}
