# Hey Muse 1.75C HK — Phase 2 Design Spec: Browser "Muse Avatar Studio"

**Date:** 2026-12-27
**Target Hardware:** Waveshare ESP32-S3-Touch-AMOLED-1.75C (`303a:1001`, 466×466 round AMOLED, 32 MB Flash, 8 MB Octal PSRAM)
**Repository:** `KenAir/hey-muse-175c-hk` (`v:\MCP\Cursor\Hey-Muse\repo`)
**Audience:** Unwire 10-person, 2-hour Hong Kong Cantonese workshop attendees (non-programmers) & personal daily use

---

## 1. Goals & Non-Goals

### Goals
1. **Zero-install browser Avatar Studio ("步驟 5：Muse 造型工坊")** inside the existing Win/Mac Web Flasher (`https://kenair.github.io/hey-muse-175c-hk/`), preserving strict CSP (`script-src 'self'; connect-src 'self'`), zero external CDNs, and zero cloud uploads of user photos.
2. **Dual customization modes** with a live interactive 466×466 circular AMOLED preview:
   - **Mode A — Virtual Pet Wardrobe (`MSPIX02` animated pack, 48×48, 5 actions, ≤ 64 KiB):** 5 original pixel pets (**經典小貓**, **熊貓 BB**, **柴犬阿柴**, **小熊貓／九節狼**, **小太空人**) + instant stackable accessories (headwear, eyewear/neckwear, color theme), automatically synthesizing 5 interactive device states (`idle`, `listening`, `thinking`, `speaking`, `tap`).
   - **Mode B — DIY Image Upload (`MSPIX01` static pack, 64×64 or 96×96, ≤ 64 KiB):** drag-and-drop PNG/JPG/WebP with 1-click conservative white-background removal, contain/cover framing, 24/48/64 color quantization + optional Floyd-Steinberg dithering, taking advantage of ESP32 native breathing/bobbing/tap-bounce feedback.
3. **Hardware-safe, atomic USB installation** via upstream `CONFIG_MUSE_PIXEL_AVATAR` (`Local Pixel Pack`), with live transfer progress bar, clear pairing-required guidance, automatic abort on error, and 1-click revert to the built-in Muse avatar.
4. **Full bilingual (`zh-HK` / `en` / `ja`) parity** across Web Flasher UI and on-device **Settings → Avatar** menu (`公仔造型`).

### Non-Goals
- No `CONFIG_MUSE_AVATAR_ANIMATIONS` (H.264 video clips) — omitted to keep `app.bin` lean and fast to build/flash.
- No multi-GIF user animation editor in Phase 2 (can be added later without firmware changes since `MSPIX02` is already enabled).
- No changes to `esp32/partitions_muse.csv`, HAL, display/touch drivers, PMU, bootloader, or eFuses.

---

## 2. Architecture & Component Boundaries

```
┌─────────────────────────────────────────────────────────────────────────┐
│ Web Flasher (Browser, strict CSP, zero external requests)               │
│                                                                         │
│  [Step 5 UI in index.html + page.js + i18n.js]                          │
│     ├── Tab 1: Virtual Pet Wardrobe  ──► avatar-pets.js (48×48 RGBA     │
│     │          (5 pets × accessories)    frames for 5 actions)          │
│     ├── Tab 2: DIY Image Upload      ──► Canvas + white-matte removal   │
│     │          (PNG/JPG/WebP)            (64×64 or 96×96 RGBA)          │
│     │                                         │                         │
│     │                                         ▼                         │
│     │                                  avatar-pack.js                   │
│     │                                  (Median-Cut palette, RGB565,     │
│     │                                   dither, IEEE CRC32, MSPIX01/02  │
│     │                                   encoder + bindPack)             │
│     │                                         │                         │
│     │                                         ▼                         │
│     └── Install / Revert buttons     ──► avatar-upload.js               │
│                                          (Web Serial transaction)       │
└──────────────────────────────────────────────┬──────────────────────────┘
                                               │ USB Serial (115200)
                                               ▼
┌─────────────────────────────────────────────────────────────────────────┐
│ Waveshare 1.75C Firmware (upstream CONFIG_MUSE_AVATAR_SYNC +            │
│                           CONFIG_MUSE_PIXEL_AVATAR)                     │
│  main/pixel_avatar.c:                                                   │
│    >pixel.local.assets       → @pixel_local_assets {"pairing_key":...}  │
│    >pixel.local.begin=N,KEY  → @pixel_install ok                        │
│    >pixel.chunk=OFF:B64      → @pixel_install ok  (≤ 600 B/chunk)       │
│    >pixel.commit             → @pixel_install ok  (CRC + atomic save)   │
│    >pixel.source=local       → @pixel_source ok                         │
│    >pixel.on / >pixel.off    → @pixel_setting ok                        │
│  components/muse/muse_pixel_art.c: LVGL strip renderer (LittleFS cache) │
└─────────────────────────────────────────────────────────────────────────┘
```

---

## 3. Firmware Changes (Minimal, Anti-Brick Safe)

1. **`esp32/devices/sdkconfig.muse-hk-workshop`**:
   - Add:
     ```ini
     CONFIG_MUSE_AVATAR_SYNC=y
     CONFIG_MUSE_PIXEL_AVATAR=y
     ```
   - Keep `CONFIG_MUSE_AVATAR_ANIMATIONS` disabled, keep `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`, and keep all 3 eFuse/encryption flags strictly unset.
2. **`esp32/tools/verify_175c_safety.py`**:
   - Add `"CONFIG_MUSE_AVATAR_SYNC": "y"` and `"CONFIG_MUSE_PIXEL_AVATAR": "y"` to `REQUIRED_EXACT`.
   - Preserve `MAX_APP_BYTES = 3,932,160` (`4 MiB - 256 KiB`), canonical `partitions_muse.csv` SHA-256 check, NVS non-overlap check, and all `FORBIDDEN_Y_FLAGS`.
3. **On-device `zh-HK` Avatar Settings Translations (`esp32/tools/hk_l10n/hk_gadget_ui.yaml`, `esp32/components/muse/muse_lang_zh_hk.inc`)**:
   - Inspect exact strings rendered by `muse_settings_ui.c` for **Settings → Avatar** (`Avatar`, `Built-in`, `My Muse`, `Local Pixel Pack`, `Pixel`, `Source`, `Clear saved avatar`, etc.) and add concise Hong Kong Traditional Chinese entries verified by `verify_zh_hk_glyphs.py` (using only existing `muse_font_cjk_noto_tc_16` + `muse_font_hk_16` glyphs — zero new tofu boxes!).

---

## 4. Browser Modules Design

### 4.1 `web-flasher/avatar-pack.js` (Pure JS MSPIX01 / MSPIX02 Compiler)
Follows [`protocols/PIXEL_AVATAR.md`](../../../protocols/PIXEL_AVATAR.md) byte-for-byte:
- **IEEE CRC32 (`crc32(bytes)`)**: standard reflected polynomial `0xEDB88320`, unsigned 32-bit.
- **RGB565 conversion**: `((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)` (little-endian `u16`), matching `avatar_pixel/compiler.py`.
- **White-background matte removal (`removeWhiteBackground(rgba, w, h)`)**: conservative 4-corner + ≥98% border near-neutral white check + 4-connected flood fill from edges (preserves enclosed white highlights such as panda belly, eyes, or astronaut helmet!).
- **Quantizer (`quantizeFrame(rgba, w, h, maxColors, dither)`)**:
  - Deterministic Median-Cut color quantizer over opaque/semi-opaque pixels (`alpha > 0`), capped to `1..64` palette entries (RGB565-deduplicated so palette indices stay compact).
  - Transparent cells (`alpha === 0`) receive index `0` and alpha `0` (guaranteed `< palette_count`).
  - Optional Floyd-Steinberg error diffusion when `dither === true` (clamped to `[0, 255]`, preserving original alpha channel).
  - Guarantees at least one pixel with `alpha > 0` (rejects fully blank images with a friendly localized error).
- **`encodeMspix01({ width, height, rgba, maxColors, dither, removeWhite, sourceKey })`**:
  - Builds 64-byte header (`MSPIX01\0`, `total_size`, `width`, `height`, `count = paletteCount`, `flags = 0`, `capabilities = 15`, 32-byte `source_key`, `payload_crc`, `header_crc`) + `palette_count * 2` RGB565 bytes + `w * h` indices + `w * h` alpha bytes.
  - Enforces `total_size <= 65536`.
- **`encodeMspix02({ width, height, actions, maxColors, dither, sourceKey })`**:
  - `actions`: array of `{ actionId, loop, frames: [{ rgba, durationMs }] }` sorted in ascending `actionId` order; requires `actionId === 0` (`idle`) with `loop === true`.
  - Validates limits: `1..10` actions, `1..30` frames/action, `<= 120` total frames, `20..5000` ms/frame, `<= 30000` ms/action, `total_size <= 65536`.
  - Writes 64-byte `MSPIX02\0` header + per-action 8-byte record (`<HHHH`) + per-frame 12-byte header (`<HHII`) + frame payload.
- **`bindPack(packBytes, pairingKeyHex)`**:
  - Validates 64-char hex `pairingKeyHex`, writes 32 decoded bytes into header offset `24..56`, recomputes `header_crc` over bytes `0..59` at offset `60..64`, returns new `Uint8Array`.

### 4.2 `web-flasher/avatar-pets.js` (Virtual Pet Wardrobe Renderer)
Procedural 48×48 pixel-art renderer (zero external PNG assets, 100% deterministic, crisp pixel art):
- **5 Original Pet Bases**:
  1. `cat` — **經典小貓** (cream/orange tabby cat with pointy ears, whiskers, blinking eyes, wagging tail)
  2. `panda` — **熊貓 BB** (round baby giant panda with black ears/eye-patches, rosy cheeks, holding a green bamboo shoot)
  3. `shiba` — **柴犬阿柴** (warm golden Shiba Inu with white cheeks/eyebrow dots, perky ears, happy tongue)
  4. `red_panda` — **小熊貓（九節狼）** (rust-orange red panda with white ear-rims/muzzle, dark markings, striped bushy tail)
  5. `astronaut` — **小太空人** (cute chibi astronaut in round visor helmet with glowing LED eyes, chest emblem, floating jetpack)
- **Accessory Layers (composable over all 5 pets)**:
  - `hat`: `none` | `bucket` (漁夫帽) | `crown` (皇冠) | `catears` (貓耳頭箍) | `santa` (聖誕帽)
  - `wear`: `none` | `shades` (黑超墨鏡) | `glasses` (圓框眼鏡) | `bowtie` (紅煲呔) | `scarf` (格仔頸巾)
  - `palette`: `classic` (經典原色) | `sakura` (粉紅甜美) | `mint` (薄荷清新) | `cyber` (暗夜賽博)
- **5 Synthesized Interactive Actions (12 frames total at 48×48, 24 colors → ~56,200 B < 65,536 B)**:
  - `idle` (ID 0, loop, 3 frames: breathing + blink)
  - `listening` (ID 1, loop, 2 frames: alert tilt + sound wave accent)
  - `thinking` (ID 2, loop, 2 frames: looking up + animated thought dots)
  - `speaking` (ID 4, loop, 3 frames: animated mouth/expression rhythm)
  - `tap` (ID 6, one-shot, 2 frames: joyful jump + floating pixel hearts)

### 4.3 `web-flasher/avatar-upload.js` (Web Serial Local Pixel Pack Installer)
Reuses the proven Web Serial patterns from `voice-config.js` (including boot-reset handling & clean `close()` rollback):
- **`AvatarUploadSession`**:
  - `connect()` / `close()`: opens Web Serial at `115200`, handles `rst:0x15` / `ESP-ROM:` boot-reset wait (up to 6.5 s for `muse: ready:`), logs masked protocol progress (never dumps full base64 chunks into log spam — logs summary offset/total!).
  - `installLocalPack(packBytes, { onProgress })`:
    1. Send `>pixel.local.assets`, parse `@pixel_local_assets {"pairing_key":"..."}`. If `@pixel_export_error identity_unavailable`, throw localized error explaining Step 2 pairing is required.
    2. Call `bindPack(packBytes, pairingKey)` to produce pairing-bound `Uint8Array`.
    3. Send `>pixel.local.begin=<len>,<pairingKey>`, expect `@pixel_install ok`.
    4. Loop `offset = 0; offset < len; offset += 600`: send `>pixel.chunk=<offset>:<base64>`, expect `@pixel_install ok`, call `onProgress(done, total)`.
    5. Send `>pixel.commit` (30 s timeout), expect `@pixel_install ok`.
    6. Send `>pixel.source=local`, expect `@pixel_source ok`.
    7. Send `>pixel.on`, expect `@pixel_setting ok`.
    8. On any mid-transfer failure after `begin`, best-effort send `>pixel.abort` so device staging memory is freed and prior avatar stays intact.
  - `restoreBuiltIn()`:
    - Sends `>pixel.source=avatar` (`@pixel_source ok`) + `>pixel.off` (`@pixel_setting ok`).

### 4.4 Web Flasher UI Integration (`index.html`, `page.js`, `i18n.js`, `style.css`)
- Add **Step 5 (`#step-avatar` — 「5. Muse 造型工坊（電子寵物換衫／自訂圖片）」)** below Step 4 (`#step-settings`), respecting `portBlocked()` mutex so no two serial tasks overlap.
- Clean 2-column responsive layout:
  - Left: Tab switcher (`電子寵物換衫` / `上傳自己圖片`), dropdown controls (or drag-and-drop file picker), action buttons (`寫入造型到裝置`, `還原內建 Muse 造型`, `下載 .mspix 備份`), progress bar, and status line.
  - Right: 220×220 circular dark AMOLED bezel canvas preview with nearest-neighbor crisp rendering + state preview pills (`待機`, `聆聽`, `思考`, `說話`, `輕拍`) + pack size badge (`e.g. 56.1 KB / 64 KB`).
- Update `web-flasher/stamp_modules.py` / `tests/vendor.test.mjs` automatically since all new `.js` files live inside `web-flasher/` with relative `./` imports!

---

## 5. Verification Plan

1. **Cross-Language Binary Conformance (`web-flasher/tests/avatar-pack.test.mjs`)**:
   - Encode `MSPIX01` (with and without white-background matting & dithering) and `MSPIX02` (all 5 virtual pets × sample accessory combos) in Node.js, then pipe the exact binary bytes into upstream Python `avatar_pixel.validate_pack()` via `execFileSync`!
   - Verify every generated pet pack is strictly `<= 65,536` bytes, has `>= 1` opaque pixel, valid CRCs, and passes upstream `validate_pack()` with zero errors.
   - Verify `bindPack()` preserves payload CRC and updates header CRC cleanly.
2. **Serial Protocol & Error-Handling Tests (`web-flasher/tests/avatar-upload.test.mjs`)**:
   - Mock Web Serial port verifying `pixel.local.assets` → `bindPack` → `pixel.local.begin` → `pixel.chunk` (600 B slicing) → `pixel.commit` → `pixel.source=local` → `pixel.on`.
   - Verify `identity_unavailable` surfaces a clear "pair in Step 2 first" localized error.
   - Verify mid-chunk error automatically sends `>pixel.abort`.
   - Verify `restoreBuiltIn()` sends `>pixel.source=avatar` + `>pixel.off`.
3. **Existing & Firmware CI Gates**:
   - All Web Flasher Node tests (`i18n.test.mjs`, `vendor.test.mjs`, `voice-config.test.mjs`, `avatar-*.test.mjs`).
   - All Python & C/C++ ASan/UBSan tests in CI (including upstream `test_pixel_art.py`, `test_pixel_backend.py`, `test_verify_175c_safety.py`, `test_muse_lang_hk.py`).
   - ESP-IDF v6.0.3 Waveshare 1.75C compile + `SAFETY PASS` (`app.bin < 3,932,160` B, zero eFuses, NVS safe).
   - Real-hardware end-to-end test on Waveshare 1.75C (`COM7`): upload 熊貓 BB / 小熊貓 animated pack + DIY PNG upload + 1-click restore!
