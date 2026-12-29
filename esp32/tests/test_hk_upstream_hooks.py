#!/usr/bin/env python3
# Copyright (c) 2026 Hey-Muse Workshop contributors.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Verify zero-cycle upstream hooks, secret masking, Language & Voice UI wiring,
and host-compiled STT/BLE hook contracts when a C/C++ compiler is available."""

from __future__ import annotations

import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MUSE = ROOT / "components" / "muse"
HK = ROOT / "components" / "muse_hk_voice"
HK_WEATHER = ROOT / "components" / "muse_hk_weather"
MAIN = ROOT / "main"


def _read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def _between(text: str, start: str, end: str) -> str:
    i = text.index(start)
    j = text.index(end, i + len(start))
    return text[i:j]


def _host_compiler(env_var: str, default: str) -> list[str] | None:
    cmd = shlex.split(os.environ.get(env_var, default))
    if not cmd or shutil.which(cmd[0]) is None:
        return None
    return cmd


class UpstreamHookContracts(unittest.TestCase):
    def test_zero_circular_dependency(self) -> None:
        muse_cmake = _read(MUSE / "CMakeLists.txt")
        self.assertNotIn("muse_hk_voice", muse_cmake)
        self.assertNotIn("hk_voice", muse_cmake)
        self.assertNotIn("muse_hk_weather", muse_cmake)
        self.assertNotIn("hk_weather", muse_cmake)

        hk_include = re.compile(r'#include\s*[<"]hk_[a-zA-Z0-9_]*\.h[>"]')
        for path in MUSE.rglob("*"):
            if path.suffix in {".c", ".cc", ".cpp", ".h", ".hpp"}:
                text = path.read_text(encoding="utf-8", errors="replace")
                self.assertIsNone(hk_include.search(text), f"{path.relative_to(ROOT)} includes hk_*.h")
                self.assertNotIn("muse_hk_voice", text, f"{path.relative_to(ROOT)} references muse_hk_voice")
                self.assertNotIn("muse_hk_weather", text, f"{path.relative_to(ROOT)} references muse_hk_weather")
                self.assertNotIn("hk_weather", text, f"{path.relative_to(ROOT)} references hk_weather")

        hk_cmake = _read(HK / "CMakeLists.txt")
        self.assertIn("REQUIRES nvs_flash cjson freertos muse", hk_cmake)
        self.assertIn('"hk_voice.c"', hk_cmake)

        weather_cmake = _read(HK_WEATHER / "CMakeLists.txt")
        self.assertIn("REQUIRES nvs_flash cjson freertos muse", weather_cmake)
        self.assertIn('"hk_weather.c"', weather_cmake)
        self.assertNotIn("muse_hk_transit", weather_cmake)

        main_cmake = _read(MAIN / "CMakeLists.txt")
        self.assertRegex(main_cmake, r"(?m)^\s*muse_hk_voice\s*$")
        self.assertRegex(main_cmake, r"(?m)^\s*muse_hk_weather\s*$")

    def test_ble_secret_masking_and_wired_usb_gate(self) -> None:
        ble_h = _read(MUSE / "muse_ble.h")
        self.assertIn("typedef bool (*muse_ble_wired_cmd_fn)", ble_h)
        self.assertIn("void muse_ble_set_wired_cmd_hook(muse_ble_wired_cmd_fn fn);", ble_h)
        self.assertIn("bool muse_ble_add_wired_cmd_hook(muse_ble_wired_cmd_fn fn);", ble_h)

        ble_c = _read(MUSE / "muse_ble.c")
        report_fn = _between(ble_c, "static void report(", "\n/* origin:")
        self.assertIn('!strcmp(cmd, "voice.stt_key")', report_fn)
        self.assertIn('!strcmp(cmd, "voice.tts_key")', report_fn)

        hook_slice = _between(ble_c, "static bool s_token_parts;", "\n/* Lines run one at a time")
        self.assertIn("s_wired_cmd_hook", hook_slice)
        self.assertIn("void muse_ble_set_wired_cmd_hook(", hook_slice)
        self.assertIn("bool muse_ble_add_wired_cmd_hook(", hook_slice)

        run_fn = _between(ble_c, "static void run_command(", "\n/* Lines run one at a time")
        self.assertIn("bool wireless = origin != MUSE_LINE_WIRED;", run_fn)
        self.assertIn("!wireless && s_wired_cmd_hook && s_wired_cmd_hook(cmd, v, &res)", run_fn)
        self.assertIn('wireless && (!strcmp(cmd, "ui_lang") || !strncmp(cmd, "voice.", 6))', run_fn)
        self.assertRegex(
            run_fn,
            r'wireless\s*&&\s*!strncmp\(cmd,\s*"weather\.",\s*8\)\)\s*\{\s*res\s*=\s*"error: wired USB only";',
        )
        self.assertIn('"error: wired USB only"', run_fn)

    def test_settings_language_voice_page_guarded_and_localized(self) -> None:
        hdr = _read(MUSE / "muse_settings_ui.h")
        self.assertIn("} muse_voice_ui_ops_t;", hdr)
        self.assertIn("void muse_settings_set_voice_ui_ops(const muse_voice_ui_ops_t *ops);", hdr)

        ui = _read(MUSE / "muse_settings_ui.c")
        setter = _between(ui, "void muse_settings_set_voice_ui_ops(", "\n}")
        for cb in ("get_ui_zh_hk", "set_ui_zh_hk", "tts_mode_label", "cycle_tts_mode",
                   "tts_voice_label", "cycle_tts_voice", "tts_voice_available",
                   "tts_tone_label", "cycle_tts_tone", "tts_tone_available",
                   "stt_mode_label", "cycle_stt_mode", "test_voice"):
            self.assertIn(f"!ops->{cb}", setter)

        home = _between(ui, "static void build_home(", "\nstatic void tick_home(")
        sound_pos = home.index('"Sound"')
        voice_guard = home.index("if (s_voice_ops)")
        voice_row = home.index('T("Language & Voice")')
        self.assertLess(sound_pos, voice_guard)
        self.assertLess(voice_guard, voice_row)

        voice_page = _between(ui, "static void build_voice_page(", "\nstatic const page_t WIFI")
        for label in ('T("Language & Voice")', 'T("UI Language")', 'T("Voice TTS")',
                      'T("Speech STT")', 'T("Test Voice")', 'T("Engine")',
                      'T("Voice")', 'T("Style")', '(void *)&VOICE_TTS'):
            self.assertIn(label, voice_page)

        on_test = _between(ui, "static void on_voice_test(", "\nstatic void build_voice_page(")
        self.assertIn('T("Playing test phrase...")', on_test)
        self.assertIn('T("TTS not ready")', on_test)

        drop_fn = _between(ui, "static void drop(lv_obj_t *p)", "static void vib_leave(")
        self.assertIn("&s_voice", drop_fn)
        self.assertIn("&s_voice_tts", drop_fn)
        drop_all_fn = _between(ui, "static void drop_all_but(", "static void show(")
        self.assertIn("&s_voice", drop_all_fn)
        self.assertIn("&s_voice_tts", drop_all_fn)
        open_fn = _between(ui, "void muse_settings_ui_open(", "void muse_settings_ui_go_home(")
        self.assertIn('{ "voice", &VOICE }', open_fn)
        self.assertIn("if (pages[i].page == &VOICE && !s_voice_ops) return;", open_fn)
        self.assertIn('!strcmp(name, "voice_tts")', open_fn)
        self.assertIn('{ s_voice, "voice" }', _between(ui, "const char *muse_settings_ui_page_name(", "\n}"))
        self.assertIn('{ s_voice_tts, "voice_tts" }', _between(ui, "const char *muse_settings_ui_page_name(", "\n}"))
        self.assertIn("else if (s_current == s_voice)", ui)
        self.assertIn("else if (s_current == s_voice_tts)", ui)
        self.assertIn('{ "voice", "voice" }', ui)
        self.assertIn('{ "voice_tts", "voice_tts" }', ui)

    def test_startup_wiring_and_psram_stack_safety(self) -> None:
        glue = _read(MAIN / "muse_glue.c")
        boot = _between(glue, "static void boot_task(", "\nstatic bool glue_console_command(")
        self.assertLess(boot.index("BIT_STORAGE"), boot.index("load_creds();"))
        self.assertLess(boot.index("load_creds();"), boot.index("hk_voice_init();"))
        self.assertLess(boot.index("hk_voice_init();"), boot.index("hk_transit_init();"))
        self.assertLess(boot.index("hk_transit_init();"), boot.index("hk_weather_init();"))
        self.assertLess(boot.index("hk_weather_init();"), boot.index("muse_app_run(muse_board_get());"))
        self.assertIn("#if CONFIG_MUSE_HK_VOICE", boot)
        self.assertRegex(boot, r"#if\s+CONFIG_MUSE_HK_WEATHER\s+hk_weather_init\(\);\s+#endif")

        self.assertIn("void hk_weather_init(void);", _read(HK_WEATHER / "include" / "hk_weather.h"))
        self.assertIn("bool muse_chat_add_local_query_hook(muse_chat_local_query_fn fn);", _read(MUSE / "muse_chat.h"))
        self.assertIn("bool muse_chat_add_local_query_hook(muse_chat_local_query_fn fn)", _read(MUSE / "muse_chat_link.c"))

        hk_h = _read(HK / "include" / "hk_voice.h")
        self.assertIn("void hk_voice_init(void);", hk_h)
        hk_c = _read(HK / "hk_voice.c")
        for call in (
            "hk_voice_config_init()",
            "muse_tts_set_provider(hk_tts_get_provider())",
            "muse_stt_set_provider(hk_stt_get_provider())",
            "hk_tts_set_test_playback_cb(muse_chat_speak_local)",
            "hk_console_set_test_speak_cb(hk_tts_test_speak)",
            "muse_ble_set_wired_cmd_hook(hk_console_command)",
            "muse_settings_set_voice_ui_ops(&s_ui_ops)",
            "muse_lang_set_zh_hk",
        ):
            self.assertIn(call, hk_c)
        self.assertIn("#if CONFIG_MUSE_UI_LANG_BILINGUAL_HK", hk_c)
        self.assertIn("#if CONFIG_MUSE_VOICE_SESSION", hk_c)
        self.assertIn("hk_voice_config_get_ui_zh_hk()", hk_c)
        self.assertIn("hk_voice_config_get_summary(", hk_c)
        self.assertNotIn("hk_voice_cfg_t", hk_c)
        self.assertIn("bool hk_voice_config_get_ui_zh_hk(void);", _read(HK / "include" / "hk_voice_config.h"))
        self.assertIn("void hk_voice_config_get_summary(hk_voice_summary_t *out);", _read(HK / "include" / "hk_voice_config.h"))
        self.assertIn("bool muse_chat_speak_local(const char *text)", _read(MUSE / "muse_chat_link.c"))

        session = _read(MUSE / "muse_chat_session.cpp")
        rec_fn = _between(session, "static bool record_ext_stt(void)", "\nstatic std::mutex s_local_lock;")
        self.assertIn("static int16_t in[MIC_RATE / 50];", rec_fn)
        self.assertIn("note_goes_on()", rec_fn)
        self.assertIn("EXT_STT_MAX_BYTES", rec_fn)
        self.assertIn("#define EXT_STT_MAX_BYTES (MIC_RATE * 2 * 15)", session)
        self.assertIn("#define EXT_STT_TIMEOUT_US (18 * 1000000LL)", session)

        stt_sec = _between(session, "/* ---- Transcribing speech (muse_stt.h)",
                           "/* ---- Speaking replies (muse_tts.h)")
        self.assertIn("psram_alloc(1024)", stt_sec)
        self.assertIn("EXT_STT_TIMEOUT_US", stt_sec)
        self.assertNotRegex(stt_sec, r"\bchar\s+\w+\[1024\]")

        speak_fn = _between(session, 'extern "C" bool muse_chat_speak_local(', "\n}\n")
        self.assertIn("psram_alloc(CAPTION_TEXT)", speak_fn)
        self.assertIn("s_local_text != nullptr || s_local_busy.load()", speak_fn)
        self.assertIn("s_local_pending.store(true)", speak_fn)
        self.assertIn("s_local_busy.store(true)", speak_fn)

        drop_conn = _between(session, "static void drop_connection(const char *why)", "\nstatic bool ")
        self.assertIn("if (in_turn && !s_turn.local_speak)", drop_conn)

        chat_loop = _between(session, "static void chat_task(void *arg)", "\n/* ---- Public API ---- */")
        self.assertIn("s_turn.local_speak && s_turn.phase == P_WAIT_REPLY", chat_loop)
        self.assertIn("s_turn.local_speak && s_turn.phase != P_IDLE ? 2", chat_loop)
        self.assertIn("record_ext_stt()", chat_loop)

        # Ensure upstream test slices stay untouched by record_ext_stt / local_speak_play.
        voice_note_slice = _between(session, "static bool send_note_part(", "static void option_unsent(")
        self.assertNotIn("record_ext_stt", voice_note_slice)
        dict_slice = _between(session, "static void dictate_begin(uint32_t gen)",
                              "static void handle(const cmd_t &cmd)")
        self.assertNotIn("local_speak_play", dict_slice)

    def test_host_stt_and_ble_hooks(self) -> None:
        cc = _host_compiler("CC", "cc")
        cxx = _host_compiler("CXX", "c++")
        if cc is None or cxx is None:
            self.skipTest("host C/C++ compiler not available (covered by CI)")

        session = _read(MUSE / "muse_chat_session.cpp")
        constants = _between(session, "#define MIC_RATE", "/* ---- Voice task")
        types = _between(session, "enum phase_t", "/* 10 KB")
        stt_sec = _between(session, "/* ---- Transcribing speech (muse_stt.h)",
                           "/* ---- Speaking replies (muse_tts.h)")
        turn_begin = _between(session, "static void turn_begin(uint32_t gen)",
                              "/* Moves mic audio to the dictation")
        rec_fn = _between(session, "static bool record_ext_stt(void)",
                          "\nstatic std::mutex s_local_lock;")
        local_sec = _between(session, "static std::mutex s_local_lock;",
                             "\n/* ---- Turn: speech ---- */")
        cmd_local_case = _between(session, "    case CMD_LOCAL_SPEAK:", "    case CMD_OPTION:")
        incoming_and_speak = _between(session, 'extern "C" bool muse_chat_incoming(void)',
                                      '\nextern "C" muse_chat_ev_t muse_chat_turn_event(')
        check_fn = _between(session, "static void check_turn(void)", "/* ---- Inbound dispatch")
        turn_finish_decl = (
            "static const muse_stt_provider_t *ext_stt_provider(void);\n"
            "static void ext_stt_cancel(void);\n"
            "static std::atomic<bool> s_local_busy{false};\n"
        )

        cpp_src = r"""
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include "host_compat.h"
#include "minimp3.h"
#include "muse_chat.h"
#include "muse_stt.h"
#include "muse_tts.h"
#include "muse_chat_priv.h"
#define MUSE_CHAT_SESSION_MAX 36
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define pdMS_TO_TICKS(ms) (ms)
#define pdTRUE 1
enum mark_t { M_TEXT, M_DONE, M_SENT, M_MP3, M_RELEASE };
static void mark(mark_t m) { (void)m; }
struct cJSON {};
static void cJSON_Delete(cJSON *p) { (void)p; }
enum cmd_type_t : uint8_t { CMD_OPTION, CMD_LOCAL_SPEAK, CMD_INCOMING };
struct cmd_t { cmd_type_t type; uint32_t gen; char *text; };
""" + constants + types + r"""
struct ev_t { muse_chat_ev_t type; uint32_t gen; char text[EV_TEXT]; };
static turn_t s_turn;
static std::atomic<uint32_t> s_gen{1};
static std::atomic<bool> s_incoming{false};
static std::atomic<const muse_tts_provider_t *> s_tts{nullptr};
static int s_marks[4];
static char s_reply_shown[EV_TEXT];
static int64_t s_now = 1000000;
static int64_t now_us(void) { return s_now; }
static void *psram_alloc(size_t n) { return malloc(n); }
static int s_note_opens = 0, s_fails = 0, s_posts = 0, s_dones = 0, s_replies = 0;
static char s_last_fail[64], s_last_post[128], s_last_reply[128];
static uint8_t s_mic_buf[32000];
static size_t s_mic_pos = 0, s_mic_len = 0;
static int s_in_dummy, s_cmds_dummy, s_events_dummy;
static int *s_in = &s_in_dummy, *s_cmds = &s_cmds_dummy, *s_events = &s_events_dummy;
static cmd_t s_last_cmd;
static int s_cmd_count = 0;
static ev_t s_last_ev;
static int s_ev_count = 0;
static int xQueueSend(int *q, const void *item, int wait) {
    (void)wait;
    if (q == s_cmds) { s_last_cmd = *static_cast<const cmd_t *>(item); s_cmd_count++; return pdTRUE; }
    if (q == s_events) { s_last_ev = *static_cast<const ev_t *>(item); s_ev_count++; return pdTRUE; }
    return 0;
}
static size_t xStreamBufferReceive(int *sb, void *dst, size_t n, int wait) {
    (void)sb; (void)wait;
    size_t avail = s_mic_len - s_mic_pos;
    if (n > avail) n = avail;
    if (n) { memcpy(dst, s_mic_buf + s_mic_pos, n); s_mic_pos += n; }
    return n;
}
static bool note_goes_on(void) { return s_gen.load() == s_turn.gen; }
static bool turn_start(uint32_t gen, bool typed) {
    (void)typed;
    s_turn = turn_t{}; s_turn.gen = gen; s_turn.tts_msg = -1; return true;
}
static bool turn_chat(void) { return true; }
const char *muse_chat_node_id(void) { return "node-1"; }
static bool open_note(void) { s_note_opens++; return true; }
static void disconnect(const char *why) { (void)why; }
static int64_t open_stream(int kind, const char *verb, const char *path, const char *ct,
                           const char *accept, const char *body, bool end_body) {
    (void)kind; (void)verb; (void)path; (void)ct; (void)accept; (void)body; (void)end_body;
    return 1;
}
#define K_DICT 0
static void on_dictation_end(bool ok) { (void)ok; }
static bool muse_options_pending(void) { return false; }
static void drain_out(void) {}
static void post(cmd_type_t type, uint32_t gen) {
    cmd_t cmd{ type, gen, nullptr };
    xQueueSend(s_cmds, &cmd, 0);
}
static bool s_incoming_used = false;
static void pending_arm(void) {}
static void log_marks(void) {}
static void turn_detach(void) {}
""" + turn_finish_decl + r"""
static void turn_finish(void) {
    s_turn.phase = P_IDLE;
    if (s_turn.local_speak) {
        s_turn.local_speak = false;
        s_local_busy.store(false);
    }
    ext_stt_cancel();
}
static void turn_done(bool complete) { (void)complete; s_dones++; turn_finish(); }
static void turn_fail(const char *why) {
    s_fails++;
    strlcpy(s_last_fail, why, sizeof(s_last_fail));
    turn_finish();
}
static void post_chat(const char *text) {
    s_posts++;
    strlcpy(s_last_post, text, sizeof(s_last_post));
    s_turn.phase = P_WAIT_REPLY;
}
static void add_reply_text(int i, const char *text) {
    (void)i;
    s_replies++;
    strlcpy(s_last_reply, text, sizeof(s_last_reply));
}
""" + stt_sec + turn_begin + rec_fn + local_sec + check_fn + incoming_and_speak + r"""
static void dispatch_cmd(const cmd_t &cmd) {
    switch (cmd.type) {
""" + cmd_local_case + r"""
    default: break;
    }
}
static bool g_enabled = false, g_begin_ok = true, g_finish_ok = true;
static muse_stt_state_t g_state = MUSE_STT_IDLE;
static int g_cancels = 0, g_finishes = 0;
static size_t g_frames = 0;
static char g_text[128];
static bool fake_enabled(void) { return g_enabled; }
static bool fake_begin(void) { return g_begin_ok; }
static void fake_audio(const int16_t *pcm, size_t frames) { (void)pcm; g_frames += frames; }
static bool fake_finish(void) { g_finishes++; return g_finish_ok; }
static muse_stt_state_t fake_state(void) { return g_state; }
static size_t fake_take_text(char *out, size_t cap) {
    strlcpy(out, g_text, cap);
    return strlen(out);
}
static void fake_cancel(void) { g_cancels++; g_state = MUSE_STT_IDLE; }
static bool fake_tts_start(const char *t) { (void)t; return true; }
static size_t fake_tts_read(uint8_t *b, size_t n) { (void)b; (void)n; return 0; }
static muse_tts_state_t fake_tts_state(void) { return MUSE_TTS_DONE; }
static void fake_tts_cancel(void) {}
static int g_local_query_calls = 0;
static char g_last_local_query[128];
static bool fake_local_query(const char *text) {
    g_local_query_calls++;
    strlcpy(g_last_local_query, text, sizeof(g_last_local_query));
    return strstr(text, "天氣") != nullptr;
}

int main() {
    static const muse_stt_provider_t partial = { fake_enabled, fake_begin, nullptr, fake_finish,
                                                 fake_state, fake_take_text, fake_cancel };
    static const muse_stt_provider_t full = { fake_enabled, fake_begin, fake_audio, fake_finish,
                                              fake_state, fake_take_text, fake_cancel };
    static const muse_tts_provider_t fake_tts = { fake_tts_start, fake_tts_read, fake_tts_state, fake_tts_cancel };

    /* 1. Missing callback rejected -> upstream open_note() fallback. */
    muse_stt_set_provider(&partial);
    turn_begin(1);
    assert(s_note_opens == 1 && !s_turn.ext_stt);

    /* 2. Disabled provider -> upstream open_note() fallback. */
    muse_stt_set_provider(&full);
    g_enabled = false;
    turn_begin(1);
    assert(s_note_opens == 2 && !s_turn.ext_stt);

    /* 3. Enabled happy path (>= 0.3s PCM -> finish -> DONE -> post_chat). */
    g_enabled = true;
    g_frames = 0; g_finishes = 0; s_posts = 0; s_fails = 0;
    s_mic_pos = 0; s_mic_len = 16000; /* 0.5 s */
    turn_begin(1);
    assert(s_turn.ext_stt && s_turn.phase == P_LISTEN && s_note_opens == 2);
    s_turn.end_requested = true;
    assert(record_ext_stt());
    assert(g_frames == 8000 && g_finishes == 1 && s_turn.phase == P_WAIT_FINAL);
    g_state = MUSE_STT_DONE;
    strlcpy(g_text, "你好世界", sizeof(g_text));
    check_turn();
    assert(s_posts == 1 && !strcmp(s_last_post, "你好世界") && !s_turn.ext_stt);

    /* 4. Short audio (< 0.3s) fails cleanly and cancels. */
    g_cancels = 0; s_fails = 0; s_mic_pos = 0; s_mic_len = 3200; /* 0.1 s */
    turn_begin(1);
    s_turn.end_requested = true;
    assert(record_ext_stt());
    assert(s_fails == 1 && !strcmp(s_last_fail, "DIDN'T CATCH THAT") && g_cancels == 1 && !s_turn.ext_stt);

    /* 5. Cancel while waiting calls stt->cancel(). */
    g_cancels = 0;
    turn_begin(1);
    assert(s_turn.ext_stt);
    turn_finish();
    assert(g_cancels == 1 && !s_turn.ext_stt);

    /* 6. Timeout uses EXT_STT_TIMEOUT_US (18 s, not 15 s). */
    g_cancels = 0; s_fails = 0; s_mic_pos = 0; s_mic_len = 16000;
    turn_begin(1);
    s_turn.end_requested = true;
    assert(record_ext_stt());
    g_state = MUSE_STT_RUNNING;
    s_now += FINAL_TIMEOUT_US + 1;
    check_turn();
    assert(s_fails == 0 && g_cancels == 0 && s_turn.ext_stt);
    s_now += (EXT_STT_TIMEOUT_US - FINAL_TIMEOUT_US);
    check_turn();
    assert(s_fails == 1 && g_cancels == 1 && !s_turn.ext_stt);

    /* 7. Null provider restores upstream behavior. */
    muse_stt_set_provider(nullptr);
    turn_begin(1);
    assert(s_note_opens == 3 && !s_turn.ext_stt);
    turn_finish();

    /* 8. local_speak ownership transfer, concurrent rejection, and offline completion. */
    s_tts.store(&fake_tts);
    s_turn.texts = static_cast<char *>(calloc(MAX_MSGS, TEXT_MAX));
    assert(muse_chat_speak_local("你好廣東話"));
    assert(muse_chat_reply_waiting());
    assert(!muse_chat_speak_local("覆蓋測試")); /* rejected while pending */
    assert(muse_chat_incoming());
    assert(s_last_cmd.type == CMD_LOCAL_SPEAK && s_last_cmd.text != nullptr);
    assert(!muse_chat_speak_local("排隊中")); /* rejected while queued/playing */
    dispatch_cmd(s_last_cmd);
    assert(s_turn.local_speak && s_turn.phase == P_WAIT_REPLY && s_replies == 1);
    assert(!strcmp(s_last_reply, "你好廣東話"));
    assert(!muse_chat_speak_local("播放中")); /* rejected while active */
    s_turn.msgs[0].tts = TTS_FINISHED;
    s_dones = 0;
    check_turn();
    assert(s_dones == 1 && s_turn.phase == P_IDLE && !s_local_busy.load());

    /* 9. CMD_LOCAL_SPEAK while busy emits DONE (not empty ERROR) and clears busy. */
    assert(muse_chat_speak_local("忙線測試"));
    assert(muse_chat_incoming());
    s_turn.phase = P_WAIT_REPLY;
    s_ev_count = 0;
    dispatch_cmd(s_last_cmd);
    assert(s_ev_count == 1 && s_last_ev.type == MUSE_CHAT_EV_DONE && !s_local_busy.load());
    s_turn.phase = P_IDLE;
    free(s_turn.texts);
    s_turn.texts = nullptr;

    /* 10. muse_chat_add_local_query_hook intercepts matching STT utterances cleanly
     *     without posting to VM while letting non-matching utterances pass through. */
    assert(!muse_chat_add_local_query_hook(nullptr));
    assert(muse_chat_add_local_query_hook(fake_local_query));
    assert(muse_chat_add_local_query_hook(fake_local_query)); /* idempotent dedup */
    muse_stt_set_provider(&full);
    g_enabled = true;
    g_local_query_calls = 0;
    s_posts = 0; s_dones = 0; s_fails = 0;
    const uint32_t gen = s_gen.load();
    s_mic_pos = 0; s_mic_len = 16000;
    turn_begin(gen);
    s_turn.end_requested = true;
    assert(record_ext_stt());
    assert(s_turn.phase == P_WAIT_FINAL);
    g_state = MUSE_STT_DONE;
    strlcpy(g_text, "今日沙田天氣點樣", sizeof(g_text));
    check_turn();
    assert(g_local_query_calls == 1 && !strcmp(g_last_local_query, "今日沙田天氣點樣"));
    assert(s_posts == 0 && s_dones == 1 && s_fails == 0);
    assert(s_turn.chat_posted && !s_turn.ext_stt && s_turn.phase == P_IDLE);

    s_mic_pos = 0; s_mic_len = 16000;
    turn_begin(gen);
    s_turn.end_requested = true;
    assert(record_ext_stt());
    assert(s_turn.phase == P_WAIT_FINAL);
    g_state = MUSE_STT_DONE;
    strlcpy(g_text, "講個笑話", sizeof(g_text));
    check_turn();
    assert(g_local_query_calls == 2 && !strcmp(g_last_local_query, "講個笑話"));
    assert(s_posts == 1 && !strcmp(s_last_post, "講個笑話") && s_dones == 1 && s_fails == 0);
    assert(s_turn.phase == P_WAIT_REPLY && !s_turn.ext_stt);
    turn_finish();
    muse_stt_set_provider(nullptr);

    free(s_ext_stt_text);
    return 0;
}
"""

        ble_c = _read(MUSE / "muse_ble.c")
        ble_slice = _between(ble_c, "static bool s_token_parts;", "\n/* Lines run one at a time")
        ble_src = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "muse_ble_gate.h"
#include "muse_line_origin.h"
#define CONFIG_MUSE_BOARD_WXM_WG1200 0
#define CONFIG_MUSE_MOTION_GESTURES 0
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_SIZE 0x104
#define MUSE_SSID_MAX 32
#define MUSE_PASS_MAX 64
#define MUSE_TOKEN_MAX 1023
#define MUSE_MIC_GAIN_MAX 36
#define MUSE_VOL_BY_PHONE 1
#define MUSE_BIG_CAPS 0
static char g_log[256];
#define ESP_LOGI(tag, fmt, ...) ((void)(tag), (void)snprintf(g_log, sizeof(g_log), fmt, __VA_ARGS__))
static const char *TAG = "muse_ble";
static void *heap_caps_calloc(size_t n, size_t s, int caps) { (void)caps; return calloc(n, s); }
static void heap_caps_free(void *p) { free(p); }
static void mbedtls_platform_zeroize(void *p, size_t n) { memset(p, 0, n); }
static void muse_state_poke(void) {}
#define BLE_HS_CONN_HANDLE_NONE 0xffff
struct os_mbuf;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE, s_status_handle;
static struct os_mbuf *ble_hs_mbuf_from_flat(const void *d, uint16_t n) { (void)d; (void)n; return NULL; }
static int ble_gatts_notify_custom(uint16_t c, uint16_t h, struct os_mbuf *om) { (void)c; (void)h; (void)om; return 0; }
static char s_last[64];
static bool set_up(void) { return true; }
static volatile int64_t s_window_until_us;
static int64_t esp_timer_get_time(void) { return 5000000; }
static bool muse_ble_setup_window_open(void) { return false; }
static bool parse_int(const char *v, int lo, int hi, int *out) { (void)v; (void)lo; (void)hi; (void)out; return false; }
static void muse_settings_set_wifi_on(bool on) { (void)on; }
static void muse_settings_set_wifi(const char *ssid, const char *pass) { (void)ssid; (void)pass; }
static void muse_wifi_forget(const char *ssid) { (void)ssid; }
static bool muse_settings_set_server_host(const char *h) { (void)h; return true; }
static void muse_settings_set_vm_id(const char *v) { (void)v; }
static esp_err_t muse_settings_set_device_token(const char *t, bool append) { (void)t; (void)append; return ESP_OK; }
static void muse_chat_test(void) {}
static void muse_voice_request_loopback(void) {}
static void muse_settings_set_volume_by(int v, int by) { (void)v; (void)by; }
static void muse_settings_set_speaker_on_by(int v, int by) { (void)v; (void)by; }
static void muse_settings_set_mic_gain(int v) { (void)v; }
static void muse_settings_set_brightness(int v) { (void)v; }
static int muse_settings_brightness_min(void) { return 10; }
static void muse_settings_set_sleep_s(int v) { (void)v; }
""" + ble_slice + r"""
static int g_hook_calls = 0;
static int g_extra_calls = 0;
static bool fake_hook(const char *cmd, const char *val, const char **res_out) {
    if (!strcmp(cmd, "voice.stt_key") || !strcmp(cmd, "voice.tts_key") || !strcmp(cmd, "ui_lang")) {
        g_hook_calls++;
        (void)val;
        *res_out = "ok";
        return true;
    }
    return false;
}
static bool fake_weather_hook(const char *cmd, const char *val, const char **res_out) {
    if (!strncmp(cmd, "weather.", 8)) {
        g_extra_calls++;
        (void)val;
        *res_out = "ok";
        return true;
    }
    return false;
}
int main(void) {
    muse_ble_set_wired_cmd_hook(fake_hook);
    assert(!muse_ble_add_wired_cmd_hook(NULL));
    assert(muse_ble_add_wired_cmd_hook(fake_weather_hook));
    assert(muse_ble_add_wired_cmd_hook(fake_weather_hook)); /* idempotent dedup */

    char c1[] = "voice.stt_key=SUPER_SECRET_STT";
    run_command(c1, MUSE_LINE_WIRED);
    assert(g_hook_calls == 1 && !strstr(g_log, "SUPER_SECRET_STT") && !strcmp(s_last, "voice.stt_key: ok"));

    char c2[] = "voice.tts_key=SUPER_SECRET_TTS";
    run_command(c2, MUSE_LINE_WIRED);
    assert(g_hook_calls == 2 && !strstr(g_log, "SUPER_SECRET_TTS") && !strcmp(s_last, "voice.tts_key: ok"));

    char c3[] = "voice.tts_key=WIRELESS_SECRET";
    run_command(c3, MUSE_LINE_WIRELESS);
    assert(g_hook_calls == 2 && !strstr(g_log, "WIRELESS_SECRET"));
    assert(!strcmp(s_last, "voice.tts_key: error: wired USB only"));

    char c4[] = "ui_lang=zh-HK";
    run_command(c4, MUSE_LINE_WIRELESS);
    assert(g_hook_calls == 2 && !strcmp(s_last, "ui_lang: error: wired USB only"));

    char c5[] = "weather.district=sha_tin";
    run_command(c5, MUSE_LINE_WIRED);
    assert(g_extra_calls == 1 && !strcmp(s_last, "weather.district: ok"));

    char c6[] = "weather.district=sha_tin";
    run_command(c6, MUSE_LINE_WIRELESS);
    assert(g_extra_calls == 1 && !strcmp(s_last, "weather.district: error: wired USB only"));
    return 0;
}
"""

        with tempfile.TemporaryDirectory(prefix="hk-hooks-") as tmp:
            out = Path(tmp)
            cpp_file = out / "stt_hook.cpp"
            cpp_exe = out / "stt_hook"
            cpp_file.write_text(cpp_src, encoding="utf-8")
            subprocess.run(
                [*cxx, "-std=gnu++17", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "tests"), "-I", str(MUSE),
                 "-I", str(ROOT / "components" / "minimp3" / "include"),
                 str(cpp_file), "-o", str(cpp_exe)],
                check=True,
            )
            subprocess.run([str(cpp_exe)], check=True)

            ble_file = out / "ble_hook.c"
            ble_exe = out / "ble_hook"
            ble_file.write_text(ble_src, encoding="utf-8")
            subprocess.run(
                [*cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                 "-include", str(ROOT / "tests" / "host_compat.h"),
                 "-I", str(MUSE), str(ble_file), str(MUSE / "muse_ble_gate.c"),
                 "-o", str(ble_exe)],
                check=True,
            )
            subprocess.run([str(ble_exe)], check=True)


if __name__ == "__main__":
    unittest.main()
