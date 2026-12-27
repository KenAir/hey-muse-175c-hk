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

"""Host C tests and static contract checks for muse_hk_voice TTS router."""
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
SECRET_IDENT_RE = re.compile(r"\b(?:stt_key|tts_key|auth_hdr)\b")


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


class HkTtsStaticContractTest(unittest.TestCase):
    def test_cmake_and_no_secret_logs(self) -> None:
        cmake = (COMP / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('"hk_tts_format.c"', cmake)
        self.assertIn('"hk_tts_router.c"', cmake)
        self.assertIn("REQUIRES nvs_flash cjson freertos muse", cmake)
        self.assertIn("esp_http_client", cmake)
        self.assertIn("mbedtls", cmake)
        self.assertIn("esp-tls", cmake)
        self.assertNotRegex(cmake, r"\bjson\b")

        for name in ("hk_tts_format.c", "hk_tts_router.c"):
            src = (COMP / name).read_text(encoding="utf-8")
            self.assertEqual(find_secret_log_hits(src), [], f"potential secret log in {name}")

        router_src = (COMP / "hk_tts_router.c").read_text(encoding="utf-8")
        self.assertIn("esp_crt_bundle_attach", router_src)
        self.assertIn("disable_auto_redirect = true", router_src)
        self.assertIn("esp_http_client_open", router_src)
        self.assertIn("esp_http_client_write", router_src)
        self.assertIn("esp_http_client_fetch_headers", router_src)
        self.assertIn("esp_http_client_read", router_src)
        self.assertIn("esp_http_client_is_complete_data_received", router_src)
        self.assertIn("esp_http_client_close", router_src)
        self.assertIn("esp_http_client_cleanup", router_src)
        self.assertNotIn("esp_http_client_perform", router_src)
        self.assertNotIn("HTTP_EVENT_ON_DATA", router_src)
        self.assertNotIn("vTaskSuspend", router_src)
        self.assertIn("MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT", router_src)
        self.assertIn("xTaskCreateWithCaps", router_src)
        self.assertIn("HK_TTS_HTTP_TIMEOUT_MS  30000", router_src)
        self.assertIn("hk_tts_next_sentence", router_src)
        self.assertIn("hk_tts_strip_id3v2", router_src)
        self.assertIn("hk_tts_build_gemini_body_ex", router_src)
        self.assertIn("hk_tts_gemini_audio_init", router_src)
        self.assertIn("hk_tts_gemini_audio_feed", router_src)
        self.assertIn("hk_tts_wav_strip_init", router_src)
        self.assertIn("hk_tts_wav_strip_feed", router_src)
        self.assertIn("hk_tts_build_azure_ssml_ex", router_src)
        self.assertIn("hk_tts_build_relay_body_ex", router_src)
        self.assertIn("hk_tts_build_minimax_body_ex", router_src)
        self.assertIn("hk_tts_minimax_sse_init", router_src)
        self.assertIn("hk_tts_minimax_sse_feed", router_src)
        self.assertIn("https://api.minimax.io/v1/t2a_v2", router_src)
        self.assertIn("HK_TTS_DECODE_CHUNK_BYTES", router_src)
        self.assertIn("HK_TTS_RING_BYTES 65536", (COMP / "include" / "hk_tts_router.h").read_text(encoding="utf-8"))
        self.assertIn("HK_TTS_MAX_TEXT_BYTES 600", (COMP / "include" / "hk_tts_format.h").read_text(encoding="utf-8"))

    def test_secret_log_scanner_catches_known_bad(self) -> None:
        bad = (
            'ESP_LOGE(TAG, "k=%s", cfg->tts_key);',
            'ESP_LOGD(TAG, "h=%s", auth_hdr);',
            'ESP_LOGW(TAG, "s=%s", stt_key);',
        )
        for sample in bad:
            with self.subTest(sample=sample):
                self.assertEqual(len(find_secret_log_hits(sample)), 1)
        self.assertEqual(find_secret_log_hits('ESP_LOGI(TAG, "fish done: %u bytes", (unsigned)n);'), [])


class HkTtsRouterHostTest(unittest.TestCase):
    def test_compiled_c_tts_format_ring_and_router_harness(self) -> None:
        cc = find_cc()
        if cc is None:
            msg = "C compiler not available for host harness (required in CI)"
            if os.environ.get("CI"):
                self.fail(msg)
            self.skipTest(msg)

        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            binary = tmp / "hk_tts_router_harness"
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
                str(ROOT / "tests" / "hk_tts_router_harness.c"),
                str(FAKES / "hk_fake_nvs.c"),
                str(COMP / "hk_voice_config.c"),
                str(COMP / "hk_stt_format.c"),
                str(COMP / "hk_tts_format.c"),
                str(COMP / "hk_tts_router.c"),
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
