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
"""Regenerates esp32/components/muse/fonts/muse_font_hk_16.c.

Builds a compact Noto Sans HK Medium 16 px 4 bpp fallback font containing
everyday Hong Kong Cantonese, HKSCS, food/place/transit, and reply-punctuation
characters that are absent from muse_font_cjk_noto_tc_16.c (Big5 Level 1).
Pins both the notofonts/noto-cjk commit and the NotoSansHK-Medium.otf SHA-256
digest before invoking lv_font_conv@1.5.3.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FONTS_DIR = ROOT / "components" / "muse" / "fonts"
TC_FONT_C = FONTS_DIR / "muse_font_cjk_noto_tc_16.c"
OUT_FONT_C = FONTS_DIR / "muse_font_hk_16.c"

COMMIT = "f8d157532fbfaeda587e826d4cd5b21a49186f7c"
FONT_URL = (
    f"https://github.com/notofonts/noto-cjk/raw/{COMMIT}/"
    "Sans/SubsetOTF/HK/NotoSansHK-Medium.otf"
)
# Pinned SHA-256 of NotoSansHK-Medium.otf from COMMIT above.
PINNED_SHA256 = "485a85d885f871887ac27b7240ab93fbec64c8cd1806f619d61c9e8d02734276"

LV_FONT_CONV_SPEC = "lv_font_conv@1.5.3"

# Core Hong Kong Cantonese characters that MUST be present in the TC + HK union.
CORE_CANTONESE_CHARS = (
    "嘅咗喺啲嘢冇佢嚟咁㗎咩噃喎嘞囉啱靚畀俾睇諗搵瞓乜嗰哋"
    "晒哂啫啵吖喔咯咧啩唓嘖呃氹嬲攰焗翳揀拎攞傾偈搞執掂勁埋仲咪"
)

# Everyday Hong Kong places, transit, food, weather, home, and dialogue chars.
HK_DAILY_CHARS = (
    "粵港澳灣仔旺咀銅鑼荃沙屯元朗埔觀塘葵涌鯉魚鰂筲箕柴杏堅尼紅磡荔枝坳坑邨廈閣坊埗滘洲嶼坪"
    "煲仔飯粥麵粉餃燒賣叉燒蝦餃腸粉檸啡奶凍走甜少冰飛砂菠蘿撻雞蛋仔魚蛋格仔餅雲吞腩撈焗扒炒河碟頭"
    "咖喱咖哩沙嗲沙茶豉油蠔油麻油腐乳臘腸潤腸番茄薯仔西蘭花菜心芥蘭蒜蓉薑蔥湯忌廉粟米冬蔭功喇沙烏冬"
    "意粉通粉菠蘿包奶黃包蓮蓉包糯米雞蘿蔔糕馬蹄糕芋頭糕楊枝甘露芒果布甸西米露合桃糊廿四味雞骨草夏枯草"
    "竹蔗茅根檸樂檸賓鴛鴦阿華田好立克杏霜鹹檸七雜果冰"
    "筷匙羹煲鑊焗爐櫃枱凳門窗燈掣插蘇叉電充電盅壺盃勺灶燜滷燴拌焦脆嫩韌膩鹹辣鮮腥"
    "牀墊被枕毯盆缸梳鏡鑰匙遮"
    "巴士鐵路站轉乘落車上車飛拍卡八達通嘟閘機扶手梯𨋢邨巴小巴的士旗錶隧道塞車遲到泊纜廂"
    "返工放工返學放學放假糧單支票轉數快找續散紙銀紙銀包鎖匙佣儲匯帳贖簽簿冊"
    "落雨雷暴颱風掛波酷熱寒冷潮濕翳焗乾爽舒服靄霧霾驟淅瀝颳飆攝"
    "攰病咳燒頭痛肚痛睇醫生食藥瞓覺醒咗沖涼刷牙洗面著衫換衫著鞋腫瘀痠痺癢暈嘔瀉痰涕哮疹痘瘡疤"
    "執屋掃地拖地洗碗洗衫晾衫買餸煮飯嗌外賣訂枱排隊買飛睇戲唱打機碌手機覆機聽電話"
    "寄信收信郵件提醒鬧鐘倒數幾點幾耐邊度點解點樣乜嘢邊個幾多幾錢"
    "貴平抵買靚醜肥瘦高矮快慢早晏遲耐新舊啱錯真假係唔係有冇好唔好得唔得掂唔掂夠唔夠凍唔凍熱唔熱"
    "肚餓口渴飽晒搞掂唔該多謝唔客氣對唔住唔好意思冇問題冇所謂隨便算啦算數唔緊要唔使客氣"
    "拜拜再見早晨午安晚安早唞辛苦晒加油叻叻乖豬傻瓜攪笑搞笑黐線痴線激氣嬲爆驚訝嚇死開心唔開心"
    "悶煩燥靜嘈吵靜音細聲大聲聽唔清楚再講一次慢啲講簡單啲講重點總結翻譯查下幫手記住忘記刪除取消確定"
    "揀選搜尋載入連線斷線重試錯誤成功失敗吋呎哩磅升"
    "麫餸燉蒸醃炒煎炸烤烘燻煮燙焯煠烚炆"
)

# Common Cantonese colloquial verbs, mouth-radical chars, HKSCS, and typography.
HK_COLLOQUIAL_EXT_CHARS = (
    "唞喐嗌嗱嘔咦嗯哦喲嚿嚡噏噍啹嗒啖噙啜啃舐"
    "唚唪唫唴唶唹啀啅啐啕啗啘啞啠啡啤啶啷啼啾喀喁喂喃喇叭喉喊喋喏喑喘喙喚喜喝喧喩喪喫喬單喱喳喵"
    "嗄嗅嗆嗇嗓嗔嗖嗚嗜嗝嗟嗡嗣嗤嗥嗦嗨嗪嗬"
    "嘵嘸嘺嘹嘻嘿噁噂噉噌噎噓噗噠噢噤噩噪噫噬噯噱噲噴噶噸噹噻噼嚀嚇嚐嚕嚗嚙囂嚥嚦嚨嚴嚶嚷嚼囀囁囃囈囊囍囑囓囔"
    "拗掟搣抌揼揞擸摷搲撩撳篤窒燶刴劏摵挍挸掹捹捽搓揉扭揑撬擭揈"
    "慳砌冧懵癲儍憨乖叻蠢呆醒歪甩嚫"
    "瞇矇睨瞌眨瞄瞅瞪瞧瞭"
    "𨋢𠻹𠱁𠵼𠺖𠺬𡃁𢯎𢳂𢶍𢸍𣲷𤓓𤶸𤷪𥄫𥅈𦧺𧨾𨀤𨃩𨉼𩗴"
    "°·–—‘’“”•…′″℃℉"
)


def parse_sfnt_cmap_codepoints(otf_path: Path) -> set[int]:
    """Parse SFNT/OTF cmap format 4 and format 12 subtables without fontTools."""
    data = otf_path.read_bytes()
    if len(data) < 12:
        raise ValueError("Font file too small")
    _sfnt_ver, num_tables = struct.unpack_from(">II", data, 0)
    num_tables = (num_tables >> 16) & 0xFFFF
    cmap_off = None
    cmap_len = 0
    for i in range(num_tables):
        tag, _chk, off, length = struct.unpack_from(">4sIII", data, 12 + i * 16)
        if tag == b"cmap":
            cmap_off = off
            cmap_len = length
            break
    if cmap_off is None or cmap_off + cmap_len > len(data):
        raise ValueError("Missing or truncated cmap table in OTF")

    _ver, num_records = struct.unpack_from(">HH", data, cmap_off)
    cps: set[int] = set()
    for i in range(num_records):
        plat_id, enc_id, rel_off = struct.unpack_from(">HHI", data, cmap_off + 4 + i * 8)
        if not ((plat_id == 3 and enc_id in (1, 10)) or plat_id == 0):
            continue
        sub_off = cmap_off + rel_off
        fmt = struct.unpack_from(">H", data, sub_off)[0]
        if fmt == 4:
            _fmt, _length, _lang, seg_count_x2 = struct.unpack_from(">HHHH", data, sub_off)
            seg_count = seg_count_x2 // 2
            end_codes_off = sub_off + 14
            start_codes_off = end_codes_off + seg_count * 2 + 2
            id_delta_off = start_codes_off + seg_count * 2
            id_range_off = id_delta_off + seg_count * 2
            for s in range(seg_count):
                end_c = struct.unpack_from(">H", data, end_codes_off + s * 2)[0]
                start_c = struct.unpack_from(">H", data, start_codes_off + s * 2)[0]
                id_delta = struct.unpack_from(">h", data, id_delta_off + s * 2)[0]
                iro = struct.unpack_from(">H", data, id_range_off + s * 2)[0]
                if start_c == 0xFFFF and end_c == 0xFFFF:
                    continue
                if iro == 0:
                    for cp in range(start_c, end_c + 1):
                        if ((cp + id_delta) & 0xFFFF) != 0:
                            cps.add(cp)
                else:
                    for cp in range(start_c, end_c + 1):
                        glyph_addr = id_range_off + s * 2 + iro + (cp - start_c) * 2
                        gid = struct.unpack_from(">H", data, glyph_addr)[0]
                        if gid != 0:
                            cps.add(cp)
        elif fmt == 12:
            _fmt, _res, _length, _lang, num_groups = struct.unpack_from(">HHIII", data, sub_off)
            grp_off = sub_off + 16
            for g in range(num_groups):
                start_c, end_c, _start_gid = struct.unpack_from(">III", data, grp_off + g * 12)
                cps.update(range(start_c, end_c + 1))
    return cps


def build_candidate_codepoints() -> set[int]:
    """Return deduplicated non-ASCII Cantonese/HKSCS candidate codepoints."""
    combined = CORE_CANTONESE_CHARS + HK_DAILY_CHARS + HK_COLLOQUIAL_EXT_CHARS
    return {ord(ch) for ch in combined if ord(ch) > 0x7F}


def find_npx() -> str:
    for name in ("npx.cmd", "npx"):
        found = shutil.which(name)
        if found:
            return found
    raise RuntimeError("npx is required to run lv_font_conv@1.5.3")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def download_font(url: str, dest: Path) -> None:
    req = urllib.request.Request(url, headers={"User-Agent": "Hey-Muse-Font-Gen/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp:
        dest.write_bytes(resp.read())


def render_font_c(raw_c: str, tmp_dir: str, otf_path: Path | None = None) -> str:
    header = (
        "/*\n"
        " * Noto Sans HK Medium from Noto Sans CJK\n"
        " * (https://github.com/notofonts/noto-cjk), an unaltered subset converted for\n"
        " * LVGL by tools/hk_l10n/gen_hk_cantonese_font.py.\n"
        " * © 2014-2021 Adobe (http://www.adobe.com/).\n"
        " * Licensed under the SIL Open Font License 1.1; see LICENSE-noto-cjk.txt.\n"
        " */\n\n"
    )
    cleaned = raw_c.replace("\r\n", "\n")
    cleaned = cleaned.replace('#include "lvgl/lvgl.h"', '#include "lvgl.h"')
    if otf_path is not None:
        cleaned = cleaned.replace(str(otf_path), "NotoSansHK-Medium.otf")
        cleaned = cleaned.replace(str(otf_path).replace("\\", "/"), "NotoSansHK-Medium.otf")
    norm_tmp = tmp_dir.replace("\\", "/")
    cleaned = cleaned.replace(tmp_dir + os.sep, "")
    cleaned = cleaned.replace(tmp_dir, "")
    cleaned = cleaned.replace(norm_tmp + "/", "")
    cleaned = cleaned.replace(norm_tmp, "")
    return header + cleaned


def main() -> int:
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")

    ap = argparse.ArgumentParser(description="Generate muse_font_hk_16.c from Noto Sans HK Medium.")
    ap.add_argument("--out", type=Path, default=OUT_FONT_C)
    ap.add_argument("--tc-font", type=Path, default=TC_FONT_C)
    ap.add_argument("--local-otf", type=Path, default=None, help="Use an already-downloaded NotoSansHK-Medium.otf")
    ap.add_argument("--print-sha256", action="store_true", help="Print OTF SHA-256 and exit without writing")
    args = ap.parse_args()

    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import verify_zh_hk_glyphs as verifier

    tc_cps = verifier.parse_lvgl_font_codepoints(args.tc_font)
    candidates = build_candidate_codepoints()

    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        otf = args.local_otf if args.local_otf else tmp / "noto_hk.otf"
        if not args.local_otf:
            download_font(FONT_URL, otf)

        digest = sha256_file(otf)
        if args.print_sha256:
            print(f"SHA256={digest}")
            return 0
        if digest.lower() != PINNED_SHA256.lower():
            print(
                f"NotoSansHK-Medium.otf: SHA-256 {digest} does not match pinned {PINNED_SHA256}; "
                f"not writing {args.out}",
                file=sys.stderr,
            )
            return 1

        hk_otf_cps = parse_sfnt_cmap_codepoints(otf)
        missing_from_tc = candidates - tc_cps
        selected = sorted(missing_from_tc & hk_otf_cps)
        dropped_not_in_otf = sorted(missing_from_tc - hk_otf_cps)

        missing_core = [ch for ch in CORE_CANTONESE_CHARS if ord(ch) not in (tc_cps | set(selected))]
        if missing_core:
            print(f"ERROR: core chars absent from NotoSansHK-Medium.otf: {missing_core}", file=sys.stderr)
            return 1

        print(
            f"Candidates={len(candidates)} TC={len(tc_cps)} "
            f"Selected(new_HK)={len(selected)} DroppedNotInOTF={len(dropped_not_in_otf)}"
        )
        if dropped_not_in_otf:
            print(
                "Dropped (not in SubsetOTF/HK): "
                + " ".join(f"{chr(cp)}(U+{cp:04X})" for cp in dropped_not_in_otf)
            )

        hex_list = ",".join(f"0x{cp:x}" for cp in selected)
        raw_out = tmp / "font.c"
        npx = find_npx()
        cmd = [
            npx,
            "-y",
            LV_FONT_CONV_SPEC,
            "--font",
            str(otf),
            "--size",
            "16",
            "--bpp",
            "4",
            "--format",
            "lvgl",
            "--lv-font-name",
            "muse_font_hk_16",
            "--no-compress",
            "-r",
            hex_list,
            "-o",
            str(raw_out),
        ]
        res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8")
        if res.returncode != 0:
            print(res.stdout + res.stderr, file=sys.stderr)
            return res.returncode

        rendered = render_font_c(raw_out.read_text(encoding="utf-8"), str(tmp), otf_path=otf)
        args.out.write_text(rendered, encoding="utf-8", newline="\n")

    gen_cps = verifier.parse_lvgl_font_codepoints(args.out)
    bmp_section = rendered.split("static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[]", 1)[1].split("};", 1)[0]
    bitmap_bytes = len(re.findall(r"0x[0-9a-fA-F]+", bmp_section))
    glyph_dsc_bytes = (len(gen_cps) + 1) * 8  # lv_font_fmt_txt_glyph_dsc_t = 8 bytes on 32-bit
    cmap_bytes = len(gen_cps) * 2 + 124
    print(
        f"Wrote {args.out} ({args.out.stat().st_size} source bytes, "
        f"{len(gen_cps)} glyphs, {bitmap_bytes} bitmap bytes, ~{bitmap_bytes + glyph_dsc_bytes + cmap_bytes} est flash bytes)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
