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

"""Host C tests and static contract checks for muse_hk_voice config & console."""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from host_cjson import cjson_dir, complete, HOST_CJSON  # noqa: E402
from host_sanitizers import sanitizer_flags  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
COMP = ROOT / "components" / "muse_hk_voice"
FAKES = ROOT / "tests" / "hk_fakes"
LINK_FAKES = ROOT / "tests" / "link_fakes"

SECRET_STT = "SUPER_SECRET_STT_VAL_9911"
SECRET_TTS = "SUPER_SECRET_TTS_VAL_8822"


LOG_CALL_RE = re.compile(r"\bESP_LOG[EWIDV]\s*\(")
SECRET_IDENT_RE = re.compile(r"\b(?:stt_key|tts_key)\b")


def find_secret_log_hits(source: str) -> list[str]:
    """Return ESP_LOG* calls whose balanced argument list references stt_key/tts_key."""
    hits: list[str] = []
    n = len(source)
    for match in LOG_CALL_RE.finditer(source):
        i = match.end() - 1  # opening '('
        depth = 0
        in_str: str | None = None
        escaped = False
        while i < n:
            ch = source[i]
            if in_str is not None:
                if escaped:
                    escaped = False
                elif ch == "\\":
                    escaped = True
                elif ch == in_str:
                    in_str = None
            else:
                if ch in ('"', "'"):
                    in_str = ch
                elif ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
                    if depth == 0:
                        stmt = source[match.start() : i + 1]
                        if SECRET_IDENT_RE.search(stmt):
                            hits.append(stmt)
                        break
            i += 1
    return hits


def find_cc() -> list[str] | None:
    env_cc = os.environ.get("CC")
    if env_cc:
        parts = shlex.split(env_cc)
        if parts and shutil.which(parts[0]):
            return parts
        return None
    for candidate in ("cc", "gcc", "clang"):
        if shutil.which(candidate):
            return [candidate]
    return None


class HkVoiceStaticContractTest(unittest.TestCase):
    def test_component_files_and_idf_v6_requires(self) -> None:
        cmake = (COMP / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('"hk_voice_config.c"', cmake)
        self.assertIn('"hk_console.c"', cmake)
        self.assertIn("REQUIRES nvs_flash cjson freertos", cmake)
        self.assertNotRegex(cmake, r"\bjson\b")
        kconfig = (COMP / "Kconfig").read_text(encoding="utf-8")
        self.assertIn("config MUSE_HK_VOICE", kconfig)
        self.assertIn("depends on MUSE_ENABLED", kconfig)

    def test_no_efuse_or_nvs_encryption_or_secret_logging(self) -> None:
        forbidden = (
            "nvs_flash_secure_init",
            "esp_efuse",
            "nvs_sec_cfg",
            "CONFIG_NVS_ENCRYPTION",
            "CONFIG_SECURE_FLASH_ENC_ENABLED",
            "CONFIG_SECURE_BOOT",
        )
        for path in sorted(COMP.rglob("*")):
            if path.suffix not in (".c", ".h", ".txt") and path.name != "Kconfig":
                continue
            text = path.read_text(encoding="utf-8")
            for term in forbidden:
                self.assertNotIn(term, text, f"{path.name} contains forbidden {term}")
            if path.suffix == ".c":
                hits = find_secret_log_hits(text)
                self.assertEqual(hits, [], f"potential key log in {path.name}: {hits}")

    def test_secret_log_scanner_catches_known_bad(self) -> None:
        bad_samples = (
            'ESP_LOGW(TAG, "err; key=%s", stt_key);',
            'ESP_LOGD(TAG, "%s", tts_key);',
            'ESP_LOGV(TAG, "a)b; %s", cfg.stt_key);',
        )
        for sample in bad_samples:
            with self.subTest(sample=sample):
                self.assertEqual(len(find_secret_log_hits(sample)), 1)
        clean_sample = 'ESP_LOGE(TAG, "ok; err=%d", (int)err);'
        self.assertEqual(find_secret_log_hits(clean_sample), [])

    def test_public_headers_expose_required_symbols(self) -> None:
        cfg_h = (COMP / "include" / "hk_voice_config.h").read_text(encoding="utf-8")
        for sym in (
            "hk_voice_config_defaults",
            "hk_voice_url_allowed",
            "hk_voice_token_safe",
            "hk_voice_tone_allowed",
            "hk_voice_config_init",
            "hk_voice_config_get",
            "hk_voice_config_set_lang_cb",
            "hk_voice_config_set_ui_zh_hk",
            "hk_voice_config_set_stt_mode",
            "hk_voice_config_set_stt_key",
            "hk_voice_config_set_stt_model",
            "hk_voice_config_set_stt_url",
            "hk_voice_config_set_tts_mode",
            "hk_voice_config_set_tts_key",
            "hk_voice_config_set_tts_model",
            "hk_voice_config_set_tts_voice",
            "hk_voice_config_set_tts_region",
            "hk_voice_config_set_tts_url",
            "hk_voice_config_set_tts_speed",
            "hk_voice_config_set_tts_pitch",
            "hk_voice_config_set_tts_tone",
            "hk_voice_config_set_hint",
        ):
            self.assertIn(sym, cfg_h)

        console_h = (COMP / "include" / "hk_console.h").read_text(encoding="utf-8")
        for sym in (
            "hk_console_format_status",
            "hk_console_set_test_speak_cb",
            "hk_console_set_write_cb",
            "hk_console_command",
        ):
            self.assertIn(sym, console_h)

        presets_h = (COMP / "include" / "hk_voice_presets.h").read_text(encoding="utf-8")
        self.assertIn('HK_GEMINI_TTS_DEFAULT_MODEL "gemini-2.5-flash-preview-tts"', presets_h)
        self.assertIn('HK_GEMINI_TTS_DEFAULT_VOICE "Aoede"', presets_h)
        self.assertIn('HK_STT_DEFAULT_MODEL        "gemini-2.5-flash-lite"', presets_h)
        self.assertIn('HK_STT_LOCAL_DEFAULT_MODEL  "whisper-1"', presets_h)
        self.assertIn('HK_MINIMAX_DEFAULT_MODEL   "speech-2.8-turbo"', presets_h)
        self.assertIn("#define HK_KEY_MAX     512", cfg_h)
        self.assertIn("HK_TTS_GEMINI = 1", cfg_h)
        self.assertIn("HK_STT_LOCAL = 2", cfg_h)
        self.assertIn("HK_TTS_MINIMAX = 4", cfg_h)

        cfg_c = (COMP / "hk_voice_config.c").read_text(encoding="utf-8")
        self.assertIn("MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT", cfg_c)

        console_c = (COMP / "hk_console.c").read_text(encoding="utf-8")
        self.assertNotIn("muse_console_write(", console_c)
        self.assertIn("fwrite(buf, 1, n, stdout)", console_c)
        self.assertIn("fflush(stdout)", console_c)


class HkVoiceConfigHostTest(unittest.TestCase):
    def test_compiled_c_config_and_console_harness(self) -> None:
        cc = find_cc()
        if cc is None:
            msg = "C compiler not available for host harness (required in CI)"
            if os.environ.get("CI"):
                self.fail(msg)
            self.skipTest(msg)

        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            binary = tmp / "hk_voice_config_harness"
            san = sanitizer_flags()
            flags = [
                *cc,
                "-std=c11",
                "-g",
                "-O1",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-DHK_HOST_TEST",
                *san,
                "-I",
                str(FAKES),
                "-I",
                str(COMP / "include"),
            ]

            cjson_obj = tmp / "cjson.o"
            cjson_candidate = cjson_dir()
            if complete(cjson_candidate):
                cjson_inc = str(cjson_candidate)
                cjson_src = str(HOST_CJSON)
            else:
                if os.environ.get("CI"):
                    self.fail(f"Real cJSON source not found at {cjson_candidate}")
                cjson_inc = str(LINK_FAKES)
                cjson_src = str(LINK_FAKES / "cJSON.c")

            res = subprocess.run(
                [
                    *cc,
                    "-std=c11",
                    "-w",
                    *san,
                    "-I",
                    cjson_inc,
                    "-c",
                    cjson_src,
                    "-o",
                    str(cjson_obj),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            compile_cmd = [
                *flags,
                "-I",
                cjson_inc,
                str(ROOT / "tests" / "hk_voice_config_harness.c"),
                str(FAKES / "hk_fake_nvs.c"),
                str(COMP / "hk_voice_config.c"),
                str(COMP / "hk_console.c"),
                str(cjson_obj),
                "-lm",
                "-o",
                str(binary),
            ]
            build = subprocess.run(compile_cmd, capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)

            run = subprocess.run(
                [str(binary)],
                capture_output=True,
                text=True,
                encoding="utf-8",
                env={
                    **os.environ,
                    "ASAN_OPTIONS": "detect_leaks=0:halt_on_error=1",
                    "UBSAN_OPTIONS": "halt_on_error=1",
                },
                timeout=15,
            )
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

            line = run.stdout.strip()
            self.assertTrue(line.startswith("@voice "), f"unexpected output: {line!r}")
            self.assertNotIn(SECRET_STT, line)
            self.assertNotIn(SECRET_TTS, line)

            data = json.loads(line[len("@voice ") :])
            self.assertEqual(
                data,
                {
                    "ui_lang": "zh_hk",
                    "stt": "gemini",
                    "stt_key_set": True,
                    "stt_model": "gemini-2.5-flash-lite",
                    "stt_url": "",
                    "tts": "gemini",
                    "tts_key_set": True,
                    "tts_model": "gemini-2.5-flash-preview-tts",
                    "tts_voice": 'voice"with\\esc',
                    "tts_region": "eastasia",
                    "tts_url": "https://relay.example.com/tts",
                    "tts_speed": 100,
                    "tts_pitch": 0,
                    "tts_tone": "neutral",
                    "hint": True,
                },
            )


if __name__ == "__main__":
    unittest.main()
