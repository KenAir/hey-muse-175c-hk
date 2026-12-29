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

"""Verify Hong Kong Traditional Chinese (zh-HK) UI localization pipeline,
Noto Sans TC glyph coverage, printf parity, and runtime bilingual wiring."""

from __future__ import annotations

import json
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MUSE = ROOT / "components" / "muse"
HK_VOICE = ROOT / "components" / "muse_hk_voice"
L10N = ROOT / "tools" / "hk_l10n"
FONT_C = MUSE / "fonts" / "muse_font_cjk_noto_tc_16.c"
HK_FONT_C = MUSE / "fonts" / "muse_font_hk_16.c"
PRESETS_H = HK_VOICE / "include" / "hk_voice_presets.h"
STRINGS_JSON = L10N / "strings_zh_hk.json"
LANG_INC = MUSE / "muse_lang_zh_hk.inc"
STYLE_YAML = L10N / "hk_gadget_ui.yaml"
GLOSSARY_JSON = L10N / "glossary_hk.json"
LOCAI_ROOT = Path(r"V:\MCP\Cursor\GameLocalization_Framework")

CORE_CANTONESE_CHARS = "嘅咗喺啲嘢冇佢嚟咁㗎咩噃喎嘞囉啱靚畀睇諗搵瞓乜嗰哋晒啫啵吖啩唓嬲攰氹焗掂搵攞"

sys.path.insert(0, str(L10N))
import build_lang_inc
import verify_zh_hk_glyphs as verifier


def _parse_inc_tables(inc_text: str) -> dict[str, list[tuple[str, str]]]:
    """Parse generated muse_lang_zh_hk.inc entries back into canonical strings."""
    tables: dict[str, list[tuple[str, str]]] = {}
    token_re = re.compile(r'"((?:[^"\\]|\\.)*)"|(LV_SYMBOL_[A-Z0-9_]+)')

    def decode_expr(expr: str) -> str:
        parts: list[str] = []
        for m in token_re.finditer(expr):
            if m.group(1) is not None:
                parts.append(verifier._c_unescape(m.group(1)))
            else:
                parts.append("{{" + m.group(2) + "}}")
        return "".join(parts)

    for name, body in re.findall(
        r"static const muse_lang_entry_t (\w+)\[\] = \{(.*?)\n\};",
        inc_text,
        re.S,
    ):
        rows: list[tuple[str, str]] = []
        for item in re.findall(r"\{([^{}]+)\}", body):
            in_str = False
            esc = False
            split_idx = -1
            for idx, ch in enumerate(item):
                if esc:
                    esc = False
                    continue
                if ch == "\\" and in_str:
                    esc = True
                    continue
                if ch == '"':
                    in_str = not in_str
                    continue
                if ch == "," and not in_str:
                    split_idx = idx
                    break
            if split_idx < 0:
                continue
            rows.append((decode_expr(item[:split_idx]), decode_expr(item[split_idx + 1 :])))
        tables[name] = rows
    return tables


class MuseLangHkTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.tc_codepoints = verifier.parse_lvgl_font_codepoints(FONT_C)
        cls.hk_codepoints = verifier.parse_lvgl_font_codepoints(HK_FONT_C)
        cls.codepoints = cls.tc_codepoints | cls.hk_codepoints
        cls.data = json.loads(STRINGS_JSON.read_text(encoding="utf-8"))
        cls.code_literals = verifier.collect_code_literals(MUSE)
        cls.forbidden = verifier.load_forbidden_terms(STYLE_YAML)
        cls.test_phrase = verifier.extract_hk_test_phrase(PRESETS_H)

    def test_font_cmap_parser_extracts_expected_big5_coverage(self) -> None:
        # Big5 TC base stays 5920; HK Cantonese fallback adds non-overlapping glyphs.
        self.assertEqual(len(self.tc_codepoints), 5920)
        self.assertGreaterEqual(len(self.hk_codepoints), 100)
        self.assertEqual(self.tc_codepoints & self.hk_codepoints, set())
        self.assertIn(ord("係"), self.codepoints)
        self.assertIn(ord("你"), self.codepoints)
        self.assertIn(ord("廣"), self.codepoints)
        self.assertIn(ord("！"), self.codepoints)
        self.assertNotIn(ord("嘅"), self.tc_codepoints)
        self.assertIn(ord("嘅"), self.hk_codepoints)
        self.assertIn(ord("嘅"), self.codepoints)
        self.assertNotIn(0x20000, self.codepoints)

        missing_core = [ch for ch in CORE_CANTONESE_CHARS if ord(ch) not in self.codepoints]
        self.assertEqual(missing_core, [], f"Missing core Cantonese chars: {missing_core}")

    def test_verifier_catches_known_bad_missing_glyph(self) -> None:
        bad_data = {
            "STATUS": [{"en": "READY", "zh_hk": "就緒\U00020000"}],
            "MESSAGES": [{"en": "Hold to talk", "zh_hk": "按住你嘅咪高峰"}],
            "MENU": [{"en": "Volume", "zh_hk": "音量"}],
        }
        # Union covers 嘅 (U+5605) so only U+20000 fails.
        errors = verifier.verify_tables(
            bad_data, self.codepoints, code_literals=None, forbidden_terms=None
        )
        self.assertTrue(any("U+20000" in e for e in errors), errors)
        self.assertFalse(any("U+5605" in e for e in errors), errors)

        # Big5-only font still catches 嘅 (U+5605).
        tc_errors = verifier.verify_tables(
            bad_data, self.tc_codepoints, code_literals=None, forbidden_terms=None
        )
        self.assertTrue(any("U+5605" in e for e in tc_errors), tc_errors)

    def test_verifier_catches_known_bad_placeholder_and_symbol_mismatch(self) -> None:
        bad_data = {
            "STATUS": [{"en": "Charging %d%%", "zh_hk": "充電中 %s%%"}],
            "MESSAGES": [{"en": "LISTENING %.1fs", "zh_hk": "聆聽中"}],
            "MENU": [{"en": "{{LV_SYMBOL_REFRESH}}  Scan for networks", "zh_hk": "搜尋網絡"}],
        }
        errors = verifier.verify_tables(
            bad_data, self.codepoints, code_literals=None, forbidden_terms=None
        )
        self.assertTrue(any("Charging %d%%" in e and "mismatch" in e for e in errors), errors)
        self.assertTrue(any("LISTENING %.1fs" in e and "mismatch" in e for e in errors), errors)
        self.assertTrue(any("LV_SYMBOL mismatch" in e for e in errors), errors)

    def test_verifier_catches_duplicate_and_unknown_english_key(self) -> None:
        bad_data = {
            "STATUS": [
                {"en": "READY", "zh_hk": "就緒"},
                {"en": "READY", "zh_hk": "準備好"},
            ],
            "MESSAGES": [{"en": "Nonexistent Workshop String XYZ", "zh_hk": "測試"}],
            "MENU": [{"en": "Volume", "zh_hk": "音量"}],
        }
        errors = verifier.verify_tables(
            bad_data,
            self.codepoints,
            code_literals=self.code_literals,
            forbidden_terms=None,
        )
        self.assertTrue(any("duplicate English key" in e for e in errors), errors)
        self.assertTrue(any("Nonexistent Workshop String XYZ" in e for e in errors), errors)

    def test_verifier_catches_forbidden_mainland_term(self) -> None:
        bad_data = {
            "STATUS": [{"en": "READY", "zh_hk": "就緒"}],
            "MESSAGES": [{"en": "Hold to talk", "zh_hk": "按住麦克风"}],
            "MENU": [{"en": "Volume", "zh_hk": "音量"}],
        }
        errors = verifier.verify_tables(
            bad_data,
            self.codepoints,
            code_literals=None,
            forbidden_terms=self.forbidden,
        )
        self.assertTrue(any("forbidden term '麦克风'" in e for e in errors), errors)

    def test_strings_json_and_hk_test_phrase_pass_full_verification(self) -> None:
        errors = verifier.verify_tables(
            self.data,
            self.codepoints,
            code_literals=self.code_literals,
            forbidden_terms=self.forbidden,
            extra_phrases={"HK_TEST_PHRASE_ZH_HK": self.test_phrase},
        )
        self.assertEqual(errors, [])

    def test_generated_lang_inc_matches_builder_and_glyphs(self) -> None:
        actual = LANG_INC.read_text(encoding="utf-8")
        expected = build_lang_inc.render_inc(self.data)
        self.assertEqual(actual, expected, "muse_lang_zh_hk.inc is out of date")

        parsed = _parse_inc_tables(actual)
        self.assertEqual(set(parsed.keys()), {"STATUS", "MESSAGES", "MENU"})
        repacked = {
            name: [{"en": en, "zh_hk": zh} for en, zh in rows]
            for name, rows in parsed.items()
        }
        errors = verifier.verify_tables(
            repacked,
            self.codepoints,
            code_literals=self.code_literals,
            forbidden_terms=self.forbidden,
        )
        self.assertEqual(errors, [])

    def test_style_yaml_and_glossary_schema_and_glyphs(self) -> None:
        yaml_text = STYLE_YAML.read_text(encoding="utf-8")
        for key in ("name:", "display_name:", "tone:", "forbidden:", "preferred:", "notes:", "examples:"):
            self.assertIn(key, yaml_text)

        glossary = json.loads(GLOSSARY_JSON.read_text(encoding="utf-8"))
        self.assertEqual(glossary.get("version"), 1)
        entries = glossary.get("entries", [])
        self.assertGreaterEqual(len(entries), 15)
        required_fields = {"source", "target", "kind", "locked", "aliases", "note", "usage_count"}
        for entry in entries:
            self.assertEqual(set(entry.keys()), required_fields)
            missing = verifier.check_text_glyphs(entry["target"], self.codepoints)
            self.assertEqual(missing, [], f"glossary missing glyph in {entry['target']!r}: {missing}")

        if LOCAI_ROOT.is_dir():
            try:
                import yaml  # noqa: F401
            except ImportError:
                pass
            else:
                sys.path.insert(0, str(LOCAI_ROOT))
                from locai.glosser import Glosser
                from locai.styles import load_style_from_yaml

                style = load_style_from_yaml(STYLE_YAML)
                self.assertEqual(style.name, "hk_gadget_ui")
                self.assertGreater(len(style.forbidden), 10)
                self.assertGreater(len(style.example_pairs), 5)
                glosser = Glosser(GLOSSARY_JSON)
                self.assertEqual(len(glosser.all_entries()), len(entries))

    def test_bilingual_hk_runtime_wiring(self) -> None:
        kconfig = (MUSE / "Kconfig").read_text(encoding="utf-8")
        self.assertIn("config MUSE_UI_LANG_BILINGUAL_HK", kconfig)
        self.assertIn("MUSE_CJK_FONT_NOTO_TC", kconfig)

        cmake = (MUSE / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("fonts/muse_font_hk_16.c", cmake)

        lang_h = (MUSE / "muse_lang.h").read_text(encoding="utf-8")
        self.assertIn(
            "#if CONFIG_MUSE_UI_LANG_BILINGUAL_HK && !CONFIG_MUSE_UI_LANG_VI && !CONFIG_MUSE_UI_LANG_PT_BR",
            lang_h,
        )
        self.assertIn("void muse_lang_set_zh_hk(bool on);", lang_h)
        self.assertIn("bool muse_lang_is_zh_hk(void);", lang_h)
        self.assertIn("const lv_font_t *muse_lang_cjk_font(void);", lang_h)

        lang_c = (MUSE / "muse_lang.c").read_text(encoding="utf-8")
        self.assertIn("#elif CONFIG_MUSE_UI_LANG_BILINGUAL_HK", lang_c)
        self.assertIn("static atomic_bool s_zh_hk = true;", lang_c)
        self.assertIn('#include "muse_lang_zh_hk.inc"', lang_c)
        self.assertIn("copies[i].fallback = muse_lang_cjk_font();", lang_c)
        self.assertIn("cjk_tc_hk.fallback = &muse_font_hk_16;", lang_c)
        self.assertIn("hk_fb = muse_font_hk_16;", lang_c)

        subs_c = (MUSE / "muse_subs.c").read_text(encoding="utf-8")
        self.assertIn("LV_FONT_DECLARE(muse_font_hk_16)", subs_c)
        self.assertIn("cjk_tc.fallback = &muse_font_hk_16;", subs_c)

        ui_c = (MUSE / "muse_ui.c").read_text(encoding="utf-8")
        self.assertIn("LV_FONT_DECLARE(muse_font_hk_16)", ui_c)
        self.assertIn("hk_fb = muse_font_hk_16;", ui_c)
        self.assertIn("cjk.fallback = &hk_fb;", ui_c)

        self.assertEqual(self.test_phrase, "你好，我係你嘅廣東話 Muse 助理！")

        hk_voice_c = (HK_VOICE / "hk_voice.c").read_text(encoding="utf-8")
        for lit in re.findall(r'"((?:[^"\\\n]|\\.)*)"', hk_voice_c):
            missing = verifier.check_text_glyphs(lit, self.codepoints)
            self.assertEqual(missing, [], f"hk_voice.c missing glyph in {lit!r}: {missing}")
            for term in self.forbidden:
                self.assertNotIn(term, lit, f"hk_voice.c forbidden term {term!r} in {lit!r}")

        settings_c = (MUSE / "muse_settings_ui.c").read_text(encoding="utf-8")
        self.assertIn("CONFIG_MUSE_UI_LANG_PT_BR || CONFIG_MUSE_UI_LANG_BILINGUAL_HK", settings_c)
        self.assertIn("const lv_font_t *sym = muse_lang_montserrat(", settings_c)
        self.assertIn('snprintf(text, sizeof(text), "%s%s", back ? LV_SYMBOL_LEFT " " : "", T(title));', settings_c)
        self.assertIn("lv_obj_add_flag(old_home, LV_OBJ_FLAG_HIDDEN);", settings_c)
        self.assertIn("lv_obj_add_flag(old_voice, LV_OBJ_FLAG_HIDDEN);", settings_c)
        self.assertIn("build_voice_page(s_tile);", settings_c)


if __name__ == "__main__":
    unittest.main()
