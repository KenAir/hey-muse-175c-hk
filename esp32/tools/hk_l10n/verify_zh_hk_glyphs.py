#!/usr/bin/env python3
"""Verify Hong Kong Traditional Chinese UI translations against firmware assets.

Checks performed:
1. Parses actual LVGL `lv_font_fmt_txt_cmap_t` tables (FORMAT0_TINY,
   SPARSE_TINY, FORMAT0_FULL) in esp32/components/muse/fonts/muse_font_cjk_noto_tc_16.c
   to build the exact set of supported Unicode codepoints.
2. Verifies zero duplicate English keys per table.
3. Verifies every English key exists verbatim as a string literal (or adjacent
   LV_SYMBOL_* expression) in esp32/components/muse/*.c*.
4. Verifies printf conversion sequences (%d, %.1f, %s, %%) and {{LV_SYMBOL_*}}
   tokens match between English and zh-HK verbatim.
5. Verifies every non-ASCII character (outside {{LV_SYMBOL_*}} placeholders and
   U+00B0 degree sign drawn by Montserrat) exists in muse_font_cjk_noto_tc_16.c.
6. Verifies HK_TEST_PHRASE_ZH_HK in hk_voice_presets.h has 100% glyph coverage.
7. Optionally verifies zero forbidden terms from hk_gadget_ui.yaml.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MUSE_DIR = ROOT / "components" / "muse"
FONT_C = MUSE_DIR / "fonts" / "muse_font_cjk_noto_tc_16.c"
HK_FONT_C = MUSE_DIR / "fonts" / "muse_font_hk_16.c"
PRESETS_H = ROOT / "components" / "muse_hk_voice" / "include" / "hk_voice_presets.h"
DEFAULT_STRINGS = Path(__file__).resolve().parent / "strings_zh_hk.json"
DEFAULT_STYLE = Path(__file__).resolve().parent / "hk_gadget_ui.yaml"

CONVERSION_RE = re.compile(
    r"%(?:[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|j|z|t|L)?[diifeEgGaA]"
    r"|[-+#0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|j|z|t|L)?[ouxXcspn%])"
)
SYMBOL_TOKEN_RE = re.compile(r"\{\{(LV_SYMBOL_[A-Z0-9_]+)\}\}")
C_TOKEN_RE = re.compile(r'"((?:[^"\\]|\\.)*)"|(LV_SYMBOL_[A-Z0-9_]+)')
TABLE_NAMES = ("STATUS", "MESSAGES", "MENU")

# Characters drawn directly by built-in Montserrat (e.g. "90° clockwise").
MONTSERRAT_EXTRA_CPS = {0x00B0}


def _c_unescape(raw: str) -> str:
    out: list[str] = []
    i = 0
    while i < len(raw):
        ch = raw[i]
        if ch == "\\" and i + 1 < len(raw):
            nxt = raw[i + 1]
            if nxt == "n":
                out.append("\n")
                i += 2
            elif nxt == "t":
                out.append("\t")
                i += 2
            elif nxt == '"':
                out.append('"')
                i += 2
            elif nxt == "\\":
                out.append("\\")
                i += 2
            elif nxt == "x":
                hex_bytes = bytearray()
                while i + 3 < len(raw) and raw[i : i + 2] == "\\x":
                    hex_bytes.append(int(raw[i + 2 : i + 4], 16))
                    i += 4
                out.append(hex_bytes.decode("utf-8"))
            else:
                out.append(nxt)
                i += 2
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def parse_lvgl_font_codepoints(font_path: Path = FONT_C) -> set[int]:
    """Parse every LVGL cmap entry in `font_path` into a set of Unicode codepoints."""
    text = font_path.read_text(encoding="utf-8")

    arrays: dict[str, list[int]] = {}
    for name, body in re.findall(
        r"static\s+const\s+uint(?:8|16|32)_t\s+(\w+)\s*\[\s*\]\s*=\s*\{([^}]*)\}",
        text,
    ):
        arrays[name] = [int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\d+", body)]

    cmaps_match = re.search(
        r"lv_font_fmt_txt_cmap_t\s+cmaps\s*\[\s*\]\s*=\s*\{(.*?)\n\};",
        text,
        re.S,
    )
    if not cmaps_match:
        raise ValueError(f"Could not find cmaps[] table in {font_path}")

    codepoints: set[int] = set()
    entries = re.findall(r"\{([^{}]+)\}", cmaps_match.group(1))
    if not entries:
        raise ValueError(f"No cmap entries found in {font_path}")

    for entry in entries:
        m_start = re.search(r"\.range_start\s*=\s*(0x[0-9a-fA-F]+|\d+)", entry)
        m_len = re.search(r"\.range_length\s*=\s*(0x[0-9a-fA-F]+|\d+)", entry)
        m_type = re.search(r"\.type\s*=\s*(LV_FONT_FMT_TXT_CMAP_[A-Z0-9_]+)", entry)
        m_ulist = re.search(r"\.unicode_list\s*=\s*(\w+)", entry)
        m_olist = re.search(r"\.glyph_id_ofs_list\s*=\s*(\w+)", entry)
        m_llen = re.search(r"\.list_length\s*=\s*(0x[0-9a-fA-F]+|\d+)", entry)
        if not (m_start and m_len and m_type):
            raise ValueError(f"Malformed cmap entry in {font_path}: {entry!r}")

        range_start = int(m_start.group(1), 0)
        range_length = int(m_len.group(1), 0)
        cmap_type = m_type.group(1)

        if cmap_type == "LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY":
            codepoints.update(range(range_start, range_start + range_length))
        elif cmap_type == "LV_FONT_FMT_TXT_CMAP_SPARSE_TINY":
            if not m_ulist or m_ulist.group(1) == "NULL":
                raise ValueError(f"SPARSE_TINY cmap missing unicode_list: {entry!r}")
            ulist = arrays[m_ulist.group(1)]
            if m_llen and int(m_llen.group(1), 0) != len(ulist):
                raise ValueError(
                    f"unicode_list length mismatch for {m_ulist.group(1)}: "
                    f"{len(ulist)} != {int(m_llen.group(1), 0)}"
                )
            for delta in ulist:
                codepoints.add(range_start + delta)
        elif cmap_type == "LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL":
            if not m_olist or m_olist.group(1) == "NULL":
                raise ValueError(f"FORMAT0_FULL cmap missing glyph_id_ofs_list: {entry!r}")
            olist = arrays[m_olist.group(1)]
            if m_llen and int(m_llen.group(1), 0) != len(olist):
                raise ValueError(
                    f"glyph_id_ofs_list length mismatch for {m_olist.group(1)}: "
                    f"{len(olist)} != {int(m_llen.group(1), 0)}"
                )
            for idx, ofs in enumerate(olist):
                if ofs != 0:
                    codepoints.add(range_start + idx)
        elif cmap_type == "LV_FONT_FMT_TXT_CMAP_SPARSE_FULL":
            if not m_ulist or m_ulist.group(1) == "NULL":
                raise ValueError(f"SPARSE_FULL cmap missing unicode_list: {entry!r}")
            ulist = arrays[m_ulist.group(1)]
            for delta in ulist:
                codepoints.add(range_start + delta)
        else:
            raise ValueError(f"Unsupported LVGL cmap type: {cmap_type}")

    return codepoints


def collect_code_literals(muse_dir: Path = MUSE_DIR) -> set[str]:
    """Collect plain string literals and adjacent LV_SYMBOL_* expressions."""
    literals: set[str] = set()
    expr_re = re.compile(
        r'(?:(?:LV_SYMBOL_[A-Z0-9_]+|"(?:[^"\\\n]|\\.)*")\s*)+'
    )
    sources = [p for p in sorted(muse_dir.glob("*.c*")) if p.name != "muse_lang.c"]
    eink_dir = muse_dir / "eink"
    if eink_dir.is_dir():
        sources.extend(sorted(eink_dir.glob("*.c*")))
    for path in sources:
        text = path.read_text(encoding="utf-8")
        # Collect plain quoted literals first (matches upstream test_muse_lang.py).
        for m in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', text):
            literals.add(_c_unescape(m.group(1)))
        # Collect composite LV_SYMBOL_* + "..." expressions.
        for m in expr_re.finditer(text):
            chunk = m.group(0)
            if "LV_SYMBOL_" not in chunk:
                continue
            parts: list[str] = []
            for tm in C_TOKEN_RE.finditer(chunk):
                if tm.group(1) is not None:
                    parts.append(_c_unescape(tm.group(1)))
                else:
                    parts.append("{{" + tm.group(2) + "}}")
            joined = "".join(parts)
            literals.add(joined)
            # Also allow stripped leading/trailing whitespace variant.
            literals.add(joined.strip())
    return literals


def load_forbidden_terms(style_path: Path) -> list[str]:
    """Load forbidden terms list from hk_gadget_ui.yaml using stdlib fallback."""
    if not style_path.is_file():
        return []
    try:
        import yaml  # type: ignore

        data = yaml.safe_load(style_path.read_text(encoding="utf-8"))
        return [str(x) for x in data.get("forbidden", [])]
    except ImportError:
        terms: list[str] = []
        in_forbidden = False
        for raw in style_path.read_text(encoding="utf-8").splitlines():
            line = raw.strip()
            if line == "forbidden:":
                in_forbidden = True
                continue
            if in_forbidden:
                if line.startswith("- "):
                    val = line[2:].strip().strip('"').strip("'")
                    if val:
                        terms.append(val)
                elif line and not line.startswith("#"):
                    break
        return terms


def check_text_glyphs(text: str, codepoints: set[int]) -> list[tuple[str, int]]:
    """Return list of `(char, codepoint)` missing from `codepoints`."""
    cleaned = SYMBOL_TOKEN_RE.sub("", text)
    missing: list[tuple[str, int]] = []
    seen: set[int] = set()
    for ch in cleaned:
        cp = ord(ch)
        if cp in (0x0A, 0x09) or (0x20 <= cp <= 0x7E) or cp in MONTSERRAT_EXTRA_CPS:
            continue
        if cp not in codepoints and cp not in seen:
            seen.add(cp)
            missing.append((ch, cp))
    return missing


def extract_hk_test_phrase(presets_path: Path = PRESETS_H) -> str:
    text = presets_path.read_text(encoding="utf-8")
    m = re.search(
        r'#define\s+HK_TEST_PHRASE_ZH_HK\s+"((?:[^"\\]|\\.)*)"', text
    )
    if not m:
        raise ValueError(f"HK_TEST_PHRASE_ZH_HK not found in {presets_path}")
    return _c_unescape(m.group(1))


def verify_tables(
    data: dict,
    codepoints: set[int],
    code_literals: set[str] | None = None,
    forbidden_terms: list[str] | None = None,
    extra_phrases: dict[str, str] | None = None,
) -> list[str]:
    errors: list[str] = []

    for table in TABLE_NAMES:
        entries = data.get(table)
        if not isinstance(entries, list) or not entries:
            errors.append(f"{table}: missing or empty entry list")
            continue
        seen: set[str] = set()
        for row in entries:
            if not isinstance(row, dict) or "en" not in row or "zh_hk" not in row:
                errors.append(f"{table}: malformed entry {row!r}")
                continue
            en = str(row["en"])
            zh = str(row["zh_hk"])

            if en in seen:
                errors.append(f"{table}: duplicate English key {en!r}")
            seen.add(en)

            if not zh:
                errors.append(f"{table}: empty translation for {en!r}")
                continue

            if code_literals is not None and en not in code_literals:
                errors.append(f"{table}: English key not found in muse/*.c*: {en!r}")

            if CONVERSION_RE.findall(zh) != CONVERSION_RE.findall(en):
                errors.append(
                    f"{table}: printf conversion mismatch for {en!r}: "
                    f"got {CONVERSION_RE.findall(zh)}, want {CONVERSION_RE.findall(en)}"
                )

            if SYMBOL_TOKEN_RE.findall(zh) != SYMBOL_TOKEN_RE.findall(en):
                errors.append(
                    f"{table}: LV_SYMBOL mismatch for {en!r}: "
                    f"got {SYMBOL_TOKEN_RE.findall(zh)}, want {SYMBOL_TOKEN_RE.findall(en)}"
                )

            missing = check_text_glyphs(zh, codepoints)
            if missing:
                detail = ", ".join(f"{ch!r}(U+{cp:04X})" for ch, cp in missing)
                errors.append(f"{table}: missing glyph(s) for {en!r}: {detail}")

            if forbidden_terms:
                plain = SYMBOL_TOKEN_RE.sub("", zh)
                for term in forbidden_terms:
                    if term and term in plain:
                        errors.append(
                            f"{table}: forbidden term {term!r} in translation of {en!r}: {zh!r}"
                        )

    if extra_phrases:
        for label, phrase in extra_phrases.items():
            missing = check_text_glyphs(phrase, codepoints)
            if missing:
                detail = ", ".join(f"{ch!r}(U+{cp:04X})" for ch, cp in missing)
                errors.append(f"{label}: missing glyph(s) in {phrase!r}: {detail}")

    return errors


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Verify zh-HK strings, placeholders, and Noto Sans TC glyph coverage."
    )
    ap.add_argument("--strings", type=Path, default=DEFAULT_STRINGS)
    ap.add_argument("--font", type=Path, default=FONT_C)
    ap.add_argument("--hk-font", type=Path, default=HK_FONT_C)
    ap.add_argument("--style", type=Path, default=DEFAULT_STYLE)
    ap.add_argument("--presets", type=Path, default=PRESETS_H)
    ap.add_argument("--skip-code-check", action="store_true")
    args = ap.parse_args()

    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")

    codepoints = parse_lvgl_font_codepoints(args.font)
    font_desc = args.font.name
    if args.hk_font and args.hk_font.is_file():
        codepoints |= parse_lvgl_font_codepoints(args.hk_font)
        font_desc = f"{args.font.name} + {args.hk_font.name}"
    data = json.loads(args.strings.read_text(encoding="utf-8"))
    code_literals = None if args.skip_code_check else collect_code_literals(MUSE_DIR)
    forbidden = load_forbidden_terms(args.style)
    extra = {"HK_TEST_PHRASE_ZH_HK": extract_hk_test_phrase(args.presets)}

    errors = verify_tables(data, codepoints, code_literals, forbidden, extra)
    if errors:
        for err in errors:
            print(f"L10N FAIL: {err}", file=sys.stderr)
        return 1

    total = sum(len(data[t]) for t in TABLE_NAMES)
    print(
        f"L10N PASS: {total} entries and HK_TEST_PHRASE_ZH_HK verified against "
        f"{len(codepoints)} codepoints in {font_desc}."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
