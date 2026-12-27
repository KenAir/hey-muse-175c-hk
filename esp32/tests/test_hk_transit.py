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

"""Host C11 (ASan/UBSan) and static contract tests for muse_hk_transit."""
from __future__ import annotations

import os
from pathlib import Path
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
COMP = ROOT / "components" / "muse_hk_transit"
FAKES = ROOT / "tests" / "hk_fakes"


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


HARNESS_C = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "hk_transit_config.h"
#include "hk_transit_console.h"
#include "hk_transit_mtr_db.h"
#include "hk_transit_parse.h"

extern void hk_fake_nvs_reset(void);

static char s_captured[4096];
static int s_write_calls = 0;
static int s_refresh_calls = 0;
static int s_speak_last_slot = -99;
static int s_goto_calls = 0;

static bool capture_write(const char *s)
{
    s_write_calls++;
    size_t n = strlen(s);
    assert(n < sizeof(s_captured));
    memcpy(s_captured, s, n + 1);
    return true;
}

static void on_refresh(void) { s_refresh_calls++; }
static bool on_speak(int slot_idx) { s_speak_last_slot = slot_idx; return true; }
static void on_goto(void) { s_goto_calls++; }

static void test_mtr_db(void)
{
    assert(hk_mtr_line_count() == 10);
    const hk_mtr_line_t *ktl = hk_mtr_find_line("KTL");
    assert(ktl != NULL && ktl->station_count == 17);
    assert(strcmp(hk_mtr_station_name("MOK"), "旺角") == 0);
    assert(strcmp(hk_mtr_station_name("RAC"), "馬場") == 0);
    assert(hk_mtr_station_name("ZZZ") == NULL);

    char dir[8], branch[8], dname[48];
    assert(hk_mtr_resolve_direction("KTL", "MOK", "KWT", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "UP") == 0 && branch[0] == '\0' && strcmp(dname, "觀塘") == 0);

    assert(hk_mtr_resolve_direction("KTL", "KWT", "MOK", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "DOWN") == 0 && branch[0] == '\0' && strcmp(dname, "旺角") == 0);

    /* TKL branch resolution: NOP -> LHP must filter LHP; NOP -> POA filters POA; POA -> LHP goes DOWN first. */
    assert(hk_mtr_resolve_direction("TKL", "NOP", "LHP", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "UP") == 0 && strcmp(branch, "LHP") == 0 && strcmp(dname, "康城") == 0);
    assert(hk_mtr_resolve_direction("TKL", "NOP", "POA", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "UP") == 0 && strcmp(branch, "POA") == 0);
    assert(hk_mtr_resolve_direction("TKL", "POA", "LHP", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "DOWN") == 0 && branch[0] == '\0');
    assert(hk_mtr_resolve_direction("TKL", "LHP", "NOP", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "DOWN") == 0);

    /* EAL branch resolution: SHT -> LOW vs SHT -> LMC. */
    assert(hk_mtr_resolve_direction("EAL", "SHT", "LOW", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "UP") == 0 && strcmp(branch, "LOW") == 0);
    assert(hk_mtr_resolve_direction("EAL", "SHT", "LMC", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));
    assert(strcmp(dir, "UP") == 0 && strcmp(branch, "LMC") == 0);

    /* Same origin & destination rejected. */
    assert(!hk_mtr_resolve_direction("KTL", "MOK", "MOK", dir, sizeof(dir), branch, sizeof(branch), dname, sizeof(dname)));

    /* Direction flip. */
    assert(hk_mtr_flip_direction("KTL", "MOK", "UP", dir, sizeof(dir), dname, sizeof(dname)));
    assert(strcmp(dir, "DOWN") == 0 && strcmp(dname, "黃埔") == 0);
    assert(hk_mtr_flip_direction("KTL", "WHA", "UP", dir, sizeof(dir), dname, sizeof(dname)));
    assert(strcmp(dir, "UP") == 0 && strcmp(dname, "調景嶺") == 0);
}

static void test_iso8601_and_parsers(void)
{
    int64_t t1 = 0, t2 = 0, t3 = 0;
    assert(hk_transit_parse_iso8601_utc("2026-12-27T23:58:00+08:00", &t1));
    assert(hk_transit_parse_iso8601_utc("2026-12-28T00:03:00+08:00", &t2));
    assert(t2 - t1 == 300);
    assert(hk_transit_parse_iso8601_utc("2026-12-27T15:58:00Z", &t3));
    assert(t3 == t1);
    assert(!hk_transit_parse_iso8601_utc("not-a-time", &t1));

    /* KMB ETA across midnight + direction filtering + null ETA handling. */
    hk_transit_slot_t kmb_slot;
    memset(&kmb_slot, 0, sizeof(kmb_slot));
    kmb_slot.op = HK_OP_KMB;
    strcpy(kmb_slot.route, "1A");
    strcpy(kmb_slot.dir, "O");
    strcpy(kmb_slot.service_type, "1");
    strcpy(kmb_slot.stop_id, "6AB438AD3AE100DD");
    strcpy(kmb_slot.stop_name, "旺角奶路臣街");
    strcpy(kmb_slot.dest_name, "尖沙咀碼頭");

    const char *kmb_json =
        "{\"data\":["
        "{\"dir\":\"I\",\"eta\":\"2026-12-27T23:59:00+08:00\",\"data_timestamp\":\"2026-12-27T23:58:00+08:00\"},"
        "{\"dir\":\"O\",\"dest_tc\":\"尖沙咀碼頭\",\"eta\":\"2026-12-27T23:58:40+08:00\",\"data_timestamp\":\"2026-12-27T23:58:00+08:00\",\"rmk_tc\":\"\"},"
        "{\"dir\":\"O\",\"dest_tc\":\"尖沙咀碼頭\",\"eta\":\"2026-12-28T00:09:00+08:00\",\"data_timestamp\":\"2026-12-27T23:58:00+08:00\",\"rmk_tc\":\"原定班次\"},"
        "{\"dir\":\"O\",\"dest_tc\":\"尖沙咀碼頭\",\"eta\":null,\"data_timestamp\":\"2026-12-27T23:58:00+08:00\",\"rmk_tc\":\"尾班車已過\"}"
        "]}";
    hk_transit_eta_t eta;
    assert(hk_transit_parse_kmb_eta(kmb_json, &kmb_slot, &eta));
    assert(eta.status == HK_ETA_OK);
    assert(eta.count == 2);
    assert(eta.eta_min[0] == 0);
    assert(eta.eta_min[1] == 11);

    /* MTR ETA with branch filtering (LHP only). */
    hk_transit_slot_t mtr_slot;
    memset(&mtr_slot, 0, sizeof(mtr_slot));
    mtr_slot.op = HK_OP_MTR;
    strcpy(mtr_slot.route, "TKL");
    strcpy(mtr_slot.dir, "UP");
    strcpy(mtr_slot.stop_id, "TKO");
    strcpy(mtr_slot.dest_code, "LHP");
    strcpy(mtr_slot.stop_name, "將軍澳");
    strcpy(mtr_slot.dest_name, "康城");

    const char *mtr_json =
        "{\"status\":1,\"data\":{\"TKL-TKO\":{\"UP\":["
        "{\"ttnt\":\"1\",\"dest\":\"POA\",\"plat\":\"1\"},"
        "{\"ttnt\":\"4\",\"dest\":\"LHP\",\"plat\":\"1\"},"
        "{\"ttnt\":\"11\",\"dest\":\"LHP\",\"plat\":\"1\"}"
        "]}}}";
    assert(hk_transit_parse_mtr_eta(mtr_json, &mtr_slot, &eta));
    assert(eta.status == HK_ETA_OK && eta.count == 2);
    assert(eta.eta_min[0] == 4 && eta.eta_min[1] == 11);
    assert(strcmp(eta.plat, "1") == 0);
    assert(strcmp(eta.dest_live, "康城") == 0);

    /* On-device bus direction & stop parsers. */
    hk_transit_dir_info_t d_o, d_i;
    assert(hk_transit_parse_kmb_route_dir(
        "{\"data\":{\"bound\":\"O\",\"service_type\":\"1\",\"orig_tc\":\"中秀茂坪\",\"dest_tc\":\"尖沙咀碼頭\"}}",
        &d_o));
    assert(d_o.valid && strcmp(d_o.dir, "O") == 0 && strcmp(d_o.dest_tc, "尖沙咀碼頭") == 0);
    assert(hk_transit_parse_ctb_route_info(
        "{\"data\":{\"orig_tc\":\"紅磡站\",\"dest_tc\":\"機場\"}}", &d_o, &d_i));
    assert(d_o.valid && d_i.valid && strcmp(d_i.dest_tc, "紅磡站") == 0);

    char sids[4][HK_TRANSIT_STOP_ID_MAX];
    size_t n_stops = hk_transit_parse_route_stops(
        "{\"data\":[{\"stop\":\"001553\"},{\"stop\":\"001775\"}]}", sids, 4);
    assert(n_stops == 2 && strcmp(sids[0], "001553") == 0 && strcmp(sids[1], "001775") == 0);
    char sname[HK_TRANSIT_NAME_MAX];
    assert(hk_transit_parse_stop_name("{\"data\":{\"name_tc\":\"旺角奶路臣街\"}}", sname, sizeof(sname)));
    assert(strcmp(sname, "旺角奶路臣街") == 0);
}

static void test_speech_and_voice_matcher(void)
{
    hk_transit_cfg_t cfg;
    hk_transit_fill_defaults(&cfg);

    hk_transit_eta_t etas[HK_TRANSIT_SLOTS_PER_PROF];
    memset(etas, 0, sizeof(etas));
    etas[0].status = HK_ETA_OK;
    etas[0].count = 2;
    etas[0].eta_min[0] = 0;
    etas[0].eta_min[1] = 11;
    etas[1].status = HK_ETA_OK;
    etas[1].count = 1;
    etas[1].eta_min[0] = 3;
    etas[2].status = HK_ETA_NO_SERVICE;
    etas[3].status = HK_ETA_ERROR;

    char speech[HK_TRANSIT_SPEECH_MAX];
    size_t len = hk_transit_format_speech(&cfg.slots[0], etas, -1, speech, sizeof(speech));
    assert(len > 20 && len < sizeof(speech));
    assert(strstr(speech, "九巴1A") != NULL);
    assert(strstr(speech, "即將到達") != NULL);
    assert(strstr(speech, "下一班11分鐘") != NULL);
    assert(strstr(speech, "港鐵觀塘線旺角站") != NULL);

    /* Single-slot speech. */
    len = hk_transit_format_speech(&cfg.slots[0], etas, 1, speech, sizeof(speech));
    assert(strstr(speech, "觀塘線") != NULL && strstr(speech, "九巴1A") == NULL);

    /* Voice query matching. */
    hk_voice_query_t q;
    hk_transit_match_voice_query("一A仲有幾耐到", &cfg, &q);
    assert(q.kind == HK_VOICE_Q_SPEAK_SLOT && q.slot_idx == 0);

    hk_transit_match_voice_query("觀塘線幾時到", &cfg, &q);
    assert(q.kind == HK_VOICE_Q_SPEAK_SLOT && q.slot_idx == 1);

    hk_transit_match_voice_query("A21 仲有幾耐", &cfg, &q);
    assert(q.kind == HK_VOICE_Q_SPEAK_SLOT && q.slot_idx == 3);

    hk_transit_match_voice_query("轉去放工組", &cfg, &q);
    assert(q.kind == HK_VOICE_Q_SWITCH_PROFILE && q.target_profile == 1);

    hk_transit_match_voice_query("返工組", &cfg, &q);
    assert(q.kind == HK_VOICE_Q_SWITCH_PROFILE && q.target_profile == 0);

    hk_transit_match_voice_query("下班車幾時到", &cfg, &q);
    assert(q.kind == HK_VOICE_Q_SPEAK_ALL);
}

static void test_config_and_console(void)
{
    hk_fake_nvs_reset();
    hk_transit_config_host_reset();
    assert(hk_transit_config_init() == ESP_OK);

    hk_transit_console_ops_t ops = {
        .on_refresh = on_refresh,
        .on_speak = on_speak,
        .on_goto_screen = on_goto,
    };
    hk_transit_console_set_ops(&ops);
    hk_transit_console_set_write_cb(capture_write);

    const char *res = "sentinel";
    /* Unrelated command returns false. */
    assert(!hk_transit_console_command("voice.status", NULL, &res));

    /* transit.status must emit full >256-byte @transit JSON line. */
    assert(hk_transit_console_command("transit.status", NULL, &res));
    assert(res != NULL && strcmp(res, "ok") == 0 && s_write_calls == 1);
    assert(strncmp(s_captured, "@transit ", 9) == 0);
    assert(strlen(s_captured) > 300);
    cJSON *j = cJSON_Parse(s_captured + 9);
    assert(j != NULL);
    assert(cJSON_GetObjectItem(j, "profile")->valueint == 0);
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(j, "slots")) == 8);
    cJSON_Delete(j);

    /* Update profile & slot, persist across re-init. */
    assert(hk_transit_console_command("transit.profile", "1", &res) && strcmp(res, "ok") == 0);
    assert(hk_transit_console_command("transit.slot", "2|kmb|268X|O|1|ABCDEF0123456789||朗豪坊|洪水橋", &res) && strcmp(res, "ok") == 0);
    assert(hk_transit_console_command("transit.slot", "3|empty", &res) && strcmp(res, "ok") == 0);

    /* Reject malformed inputs. */
    assert(hk_transit_console_command("transit.profile", "2", &res) && strncmp(res, "error:", 6) == 0);
    assert(hk_transit_console_command("transit.slot", "9|kmb|1A|O|1|123||a|b", &res) && strncmp(res, "error:", 6) == 0);
    assert(hk_transit_console_command("transit.slot", "0|mtr|KTL|O||MOK||旺角|調景嶺", &res) && strncmp(res, "error:", 6) == 0);

    /* Re-init from fake NVS and verify persistence. */
    hk_transit_config_host_reset();
    assert(hk_transit_config_init() == ESP_OK);
    assert(hk_transit_config_get_profile() == 1);
    hk_transit_slot_t s;
    assert(hk_transit_config_get_slot(2, &s) && s.op == HK_OP_KMB && strcmp(s.route, "268X") == 0);
    assert(hk_transit_config_get_slot(3, &s) && s.op == HK_OP_EMPTY);

    /* Action commands. */
    assert(hk_transit_console_command("transit.refresh", NULL, &res) && strcmp(res, "ok") == 0 && s_refresh_calls == 1);
    assert(hk_transit_console_command("transit.speak", NULL, &res) && strcmp(res, "ok") == 0 && s_speak_last_slot == -1);
    assert(hk_transit_console_command("transit.speak", "5", &res) && strcmp(res, "ok") == 0 && s_speak_last_slot == 5);
    assert(hk_transit_console_command("transit.goto", NULL, &res) && strcmp(res, "ok") == 0 && s_goto_calls == 1);
    assert(hk_transit_console_command("transit.reset", NULL, &res) && strcmp(res, "ok") == 0);
    assert(hk_transit_config_get_profile() == 0);
}

int main(void)
{
    test_mtr_db();
    test_iso8601_and_parsers();
    test_speech_and_voice_matcher();
    test_config_and_console();
    printf("ALL HK TRANSIT HOST C TESTS PASSED\n");
    return 0;
}
"""


class HkTransitStaticContractTest(unittest.TestCase):
    def test_component_files_and_idf_requires(self) -> None:
        cmake = (COMP / "CMakeLists.txt").read_text(encoding="utf-8")
        for fname in (
            '"hk_transit_mtr_db.c"',
            '"hk_transit_config.c"',
            '"hk_transit_parse.c"',
            '"hk_transit_console.c"',
            '"hk_transit_net.c"',
            '"hk_transit_ui.c"',
            '"hk_transit.c"',
        ):
            self.assertIn(fname, cmake)
        self.assertIn("REQUIRES nvs_flash cjson freertos muse", cmake)
        kconfig = (COMP / "Kconfig").read_text(encoding="utf-8")
        self.assertIn("config MUSE_HK_TRANSIT", kconfig)
        self.assertIn("depends on MUSE_ENABLED", kconfig)

    def test_no_efuse_or_forbidden_apis(self) -> None:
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

    def test_console_uses_stdout_vfs_not_256b_console_write(self) -> None:
        console_c = (COMP / "hk_transit_console.c").read_text(encoding="utf-8")
        self.assertIn("fwrite(", console_c)
        self.assertIn("fflush(stdout)", console_c)
        self.assertNotIn("muse_console_write(", console_c)
        net_c = (COMP / "hk_transit_net.c").read_text(encoding="utf-8")
        self.assertIn("HKPOST_ROOT_CA3_PEM", net_c)
        ca_h = (COMP / "hk_transit_ca.h").read_text(encoding="utf-8")
        self.assertIn("BEGIN CERTIFICATE", ca_h)


class HkTransitHostCUnitTest(unittest.TestCase):
    def test_compile_and_run_with_sanitizers(self) -> None:
        cc = find_cc()
        if not cc:
            if os.environ.get("CI"):
                self.fail("No C compiler available in CI")
            self.skipTest("No host C compiler (cc/gcc/clang) found on PATH")
        cj_dir = cjson_dir()
        if not cj_dir or not complete(cj_dir):
            if os.environ.get("CI"):
                self.fail("cJSON source not available in CI")
            self.skipTest("cJSON source not found locally (set CJSON_SOURCE_DIR)")

        with tempfile.TemporaryDirectory(prefix="hk_transit_test_") as td:
            td_path = Path(td)
            harness = td_path / "harness.c"
            harness.write_text(HARNESS_C, encoding="utf-8")
            exe = td_path / "test_hk_transit"
            san = sanitizer_flags("-fno-sanitize-recover=all")
            cmd = [
                *cc,
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-DHK_HOST_TEST=1",
                *san,
                f"-I{COMP / 'include'}",
                f"-I{FAKES}",
                f"-I{cj_dir}",
                str(harness),
                str(COMP / "hk_transit_mtr_db.c"),
                str(COMP / "hk_transit_config.c"),
                str(COMP / "hk_transit_parse.c"),
                str(COMP / "hk_transit_console.c"),
                str(FAKES / "hk_fake_nvs.c"),
                str(cj_dir / "cJSON.c"),
                "-o",
                str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, f"Compile failed:\n{res.stdout}\n{res.stderr}")
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, f"Test run failed:\n{run.stdout}\n{run.stderr}")
            self.assertIn("ALL HK TRANSIT HOST C TESTS PASSED", run.stdout)


if __name__ == "__main__":
    unittest.main()
