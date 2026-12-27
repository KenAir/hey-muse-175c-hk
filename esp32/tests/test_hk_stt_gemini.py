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

"""Host C tests and static contract checks for muse_hk_voice Gemini STT."""
from __future__ import annotations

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
MUSE_INC = ROOT / "components" / "muse"

LOG_CALL_RE = re.compile(r"\bESP_LOG[EWIDV]\s*\(")
SECRET_IDENT_RE = re.compile(r"\b(?:stt_key|tts_key|auth_hdr|key_hdr|s_key_hdr)\b")


def find_secret_log_hits(source: str) -> list[str]:
    """Return ESP_LOG* calls whose balanced argument list references key/auth buffers."""
    hits: list[str] = []
    n = len(source)
    for match in LOG_CALL_RE.finditer(source):
        i = match.end() - 1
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


class HkSttStaticContractTest(unittest.TestCase):
    def test_cmake_interface_and_no_secret_logs(self) -> None:
        cmake = (COMP / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('"hk_stt_format.c"', cmake)
        self.assertIn('"hk_stt_gemini.c"', cmake)
        self.assertIn("REQUIRES nvs_flash cjson freertos muse", cmake)
        self.assertIn("esp_http_client", cmake)
        self.assertIn("mbedtls", cmake)
        self.assertIn("esp-tls", cmake)
        self.assertIn("esp_timer", cmake)

        muse_stt_h = (MUSE_INC / "muse_stt.h").read_text(encoding="utf-8")
        for sym in (
            "MUSE_STT_IDLE",
            "MUSE_STT_RECORDING",
            "MUSE_STT_RUNNING",
            "MUSE_STT_DONE",
            "MUSE_STT_FAILED",
            "muse_stt_provider_t",
            "muse_stt_set_provider",
        ):
            self.assertIn(sym, muse_stt_h)

        for name in ("hk_stt_format.c", "hk_stt_gemini.c"):
            src = (COMP / name).read_text(encoding="utf-8")
            self.assertEqual(find_secret_log_hits(src), [], f"potential secret log in {name}")

        gemini_src = (COMP / "hk_stt_gemini.c").read_text(encoding="utf-8")
        self.assertIn("x-goog-api-key", gemini_src)
        self.assertNotIn("?key=", gemini_src)
        self.assertIn("esp_crt_bundle_attach", gemini_src)
        self.assertIn("disable_auto_redirect = true", gemini_src)
        self.assertIn("esp_http_client_open", gemini_src)
        self.assertIn("esp_http_client_write", gemini_src)
        self.assertIn("esp_http_client_fetch_headers", gemini_src)
        self.assertIn("esp_http_client_read", gemini_src)
        self.assertIn("esp_http_client_is_complete_data_received", gemini_src)
        self.assertIn("esp_http_client_close", gemini_src)
        self.assertIn("esp_http_client_cleanup", gemini_src)
        self.assertNotIn("esp_http_client_perform", gemini_src)
        self.assertNotIn("vTaskSuspend", gemini_src)
        self.assertIn("MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT", gemini_src)
        self.assertIn("xTaskCreateWithCaps", gemini_src)
        self.assertIn("HK_STT_TASK_STACK      10240", gemini_src)
        self.assertIn("HK_STT_HTTP_TIMEOUT_MS 5000", gemini_src)
        self.assertIn("HK_STT_DEADLINE_US     15000000LL", gemini_src)
        self.assertIn("esp_timer_get_time()", gemini_src)
        self.assertIn("content_len > (int64_t)(HK_STT_RESP_BUF_BYTES - 1U)", gemini_src)
        self.assertIn("atomic_compare_exchange_strong_explicit", gemini_src)
        self.assertNotIn("atomic_store_explicit(&s_gen_state", gemini_src)
        psram_match = re.search(
            r"hk_psram_alloc\s*\([^)]*\)\s*\{(?P<body>.*?)\}",
            gemini_src,
            re.S,
        )
        self.assertIsNotNone(psram_match)
        psram_non_host = psram_match.group("body").split("#else", 1)[0]
        self.assertIn("heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)", psram_non_host)
        self.assertNotIn("malloc(n)", psram_non_host.replace("heap_caps_malloc(n", ""))

        format_src = (COMP / "hk_stt_format.c").read_text(encoding="utf-8")
        self.assertIn("cJSON_ParseWithLengthOpts(json, json_len, &end, 0)", format_src)
        self.assertIn("end != json + json_len", format_src)

        gemini_hdr = (COMP / "include" / "hk_stt_gemini.h").read_text(encoding="utf-8")
        self.assertIn("HK_STT_RESP_BUF_BYTES  16384", gemini_hdr)
        self.assertIn("HK_STT_B64_CHUNK_BYTES 4096", gemini_hdr)
        self.assertIn("HK_STT_B64_RAW_SLICE   3000", gemini_hdr)
        self.assertIn("HK_STT_TEXT_BUF_BYTES  1024", gemini_hdr)

    def test_secret_log_scanner_catches_known_bad(self) -> None:
        bad = (
            'ESP_LOGE(TAG, "k=%s", cfg->stt_key);',
            'ESP_LOGD(TAG, "h=%s", s_key_hdr);',
            'ESP_LOGW(TAG, "x=%s", key_hdr);',
            'ESP_LOGI(TAG, "a=%s", auth_hdr);',
            'ESP_LOGE(TAG, "t=%s", cfg->tts_key);',
        )
        for sample in bad:
            with self.subTest(sample=sample):
                self.assertEqual(len(find_secret_log_hits(sample)), 1)
        self.assertEqual(
            find_secret_log_hits('ESP_LOGI(TAG, "gemini stt done: wav=%uB", (unsigned)n);'),
            [],
        )


class HkSttGeminiHostTest(unittest.TestCase):
    def test_compiled_c_stt_format_and_provider_harness(self) -> None:
        cc = find_cc()
        if cc is None:
            msg = "C compiler not available for host harness (required in CI)"
            if os.environ.get("CI"):
                self.fail(msg)
            self.skipTest(msg)

        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            binary = tmp / "hk_stt_gemini_harness"
            san = sanitizer_flags()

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
                "-I",
                str(MUSE_INC),
                "-I",
                cjson_inc,
                str(ROOT / "tests" / "hk_stt_gemini_harness.c"),
                str(FAKES / "hk_fake_nvs.c"),
                str(COMP / "hk_voice_config.c"),
                str(COMP / "hk_stt_format.c"),
                str(COMP / "hk_stt_gemini.c"),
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
            self.assertEqual(run.stdout.strip(), "OK")


if __name__ == "__main__":
    unittest.main()
