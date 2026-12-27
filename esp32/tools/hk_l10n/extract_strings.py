#!/usr/bin/env python3
"""Extract English UI keys for the Hong Kong Traditional Chinese table.

Pulls the full STATUS, MESSAGES, and MENU English keys from the PT_BR section
of esp32/components/muse/muse_lang.c (including LV_SYMBOL_* composite strings)
and appends the workshop's Language & Voice / Settings home keys.
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MUSE_LANG_C = ROOT / "components" / "muse" / "muse_lang.c"
DEFAULT_OUT = Path(__file__).resolve().parent / "strings_en.json"

PT_START = "#elif CONFIG_MUSE_UI_LANG_PT_BR\n"
PT_END = "#endif /* language tables */"

TABLE_RE = re.compile(
    r"static const muse_lang_entry_t (\w+)\[\] = \{(.*?)\n\};", re.S
)
TOKEN_RE = re.compile(r'"((?:[^"\\]|\\.)*)"|(LV_SYMBOL_[A-Z0-9_]+)')

# Additional workshop and Settings home strings verified in muse/*.c*.
EXTRA_MENU_KEYS = (
    "Language & Voice",
    "UI Language",
    "Voice TTS",
    "Speech STT",
    "Test Voice",
    "Playing test phrase...",
    "TTS not ready",
    "ZH-HK",
    "EN",
    "Wake word",
    "Display",
    "Passcode",
    "Talk",
    "About",
    "Developer",
    "Live call",
    "Watch face",
    "Appearance",
    "Avatar",
    "Chat",
    "Tap again",
    "Main",
    "Side",
    "Both",
    "Button",
    "Start",
    "End",
    "Always",
    "10 seconds",
    "10 s",
    "Upright",
    "Upside down",
    "90\\xc2\\xb0 clockwise",
    "90\\xc2\\xb0 counterclockwise",
)


def _c_unescape(raw: str) -> str:
    """Decode C string literal escapes into a Python string."""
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


def _parse_c_expr(expr: str) -> str:
    """Convert a C adjacent-literal/LV_SYMBOL expression to canonical text."""
    parts: list[str] = []
    for m in TOKEN_RE.finditer(expr):
        if m.group(1) is not None:
            parts.append(_c_unescape(m.group(1)))
        else:
            parts.append("{{" + m.group(2) + "}}")
    return "".join(parts)


def _split_top_level_comma(entry_body: str) -> tuple[str, str] | None:
    """Split `{ key_expr, val_expr }` outside quoted strings."""
    in_str = False
    esc = False
    for idx, ch in enumerate(entry_body):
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
            return entry_body[:idx].strip(), entry_body[idx + 1 :].strip()
    return None


def _strip_c_comments(body: str) -> str:
    return re.sub(r"/\*.*?\*/", "", body, flags=re.S)


def extract_entries(muse_lang_path: Path = MUSE_LANG_C) -> dict[str, list[str]]:
    text = muse_lang_path.read_text(encoding="utf-8")
    pt_slice = text[text.index(PT_START) : text.index(PT_END)]
    tables: dict[str, list[str]] = {}
    for name, raw_body in TABLE_RE.findall(pt_slice):
        body = _strip_c_comments(raw_body)
        keys: list[str] = []
        seen: set[str] = set()
        # Each initializer sits inside `{ ... },` without nested braces.
        for item in re.findall(r"\{([^{}]+)\}", body):
            pair = _split_top_level_comma(item)
            if not pair:
                continue
            key = _parse_c_expr(pair[0])
            if key and key not in seen:
                seen.add(key)
                keys.append(key)
        tables[name] = keys

    menu = tables.setdefault("MENU", [])
    menu_seen = set(menu)
    for raw_extra in EXTRA_MENU_KEYS:
        extra = _c_unescape(raw_extra)
        if extra not in menu_seen:
            menu_seen.add(extra)
            menu.append(extra)
    return tables


def main() -> int:
    ap = argparse.ArgumentParser(description="Extract UI English keys from muse_lang.c.")
    ap.add_argument("--muse-lang", type=Path, default=MUSE_LANG_C)
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT)
    args = ap.parse_args()

    tables = extract_entries(args.muse_lang)
    payload = {"version": 1, "source": "muse_lang.c (PT_BR + HK workshop)", **tables}
    args.out.write_text(
        json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    counts = {k: len(v) for k, v in tables.items()}
    print(f"Extracted {sum(counts.values())} keys to {args.out}: {counts}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
