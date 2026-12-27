# Hey Muse 1.75C HK — Phase 2 "Browser Muse Avatar Studio" Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a zero-install, strict-CSP browser "Muse 造型工坊" (Step 5 of the Web Flasher) with 5 animated pixel virtual pets (經典小貓, 熊貓 BB, 柴犬阿柴, 小熊貓／九節狼, 小太空人 + stackable wardrobe accessories → `MSPIX02`) and DIY PNG/JPG/WebP image upload with 1-click white-background removal (`MSPIX01`), installing safely over USB Serial onto upstream `CONFIG_MUSE_PIXEL_AVATAR`.

**Architecture:** Enable upstream `CONFIG_MUSE_AVATAR_SYNC=y` and `CONFIG_MUSE_PIXEL_AVATAR=y` in the 1.75C workshop sdkconfig overlay (no H.264 video animations, no custom C renderer, no partition/HAL/eFuse edits). Implement modular pure-JS browser compilation (`avatar-pack.js`, `avatar-pets.js`) and Web Serial atomic transfer (`avatar-upload.js`), cross-validated byte-for-byte against upstream Python `avatar_pixel.validate_pack()`.

**Tech Stack:** ESP-IDF v6.0.3 (`CONFIG_MUSE_PIXEL_AVATAR`), Vanilla ES Modules + HTML5 Canvas + Web Serial API, Node.js `node:test`, Python `unittest` (`avatar_pixel.validate_pack`).

## Global Constraints
- Zero eFuse writes (`CONFIG_SECURE_BOOT`, `CONFIG_SECURE_FLASH_ENC_ENABLED`, `CONFIG_NVS_ENCRYPTION` strictly unset).
- Zero edits to `esp32/partitions_muse.csv`, HAL, display/touch/PMU drivers, bootloader, or `web-flasher/vendor/esp-web-tools/`.
- `app.bin` strictly `< 3,932,160` bytes (`4 MiB - 256 KiB`).
- Strict CSP (`default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'none'`). Zero inline event handlers, zero external CDNs.
- Every `zh-HK` / `en` / `ja` i18n key must maintain parity (`tests/i18n.test.mjs`) and every on-device `zh-HK` glyph must pass `verify_zh_hk_glyphs.py`.

---

### Task 1: Firmware Pixel Avatar Enablement, Safety Gate & `zh-HK` Avatar Menu

**Files:**
- Modify: `esp32/devices/sdkconfig.muse-hk-workshop`
- Modify: `esp32/tools/verify_175c_safety.py`
- Modify: `esp32/tests/test_verify_175c_safety.py`
- Modify: `esp32/tools/hk_l10n/hk_gadget_ui.yaml`
- Modify: `esp32/components/muse/muse_lang_zh_hk.inc`

**Interfaces:**
- Produces: Firmware accepting `>pixel.local.assets`, `>pixel.local.begin=SIZE,KEY`, `>pixel.chunk=OFF:B64`, `>pixel.commit`, `>pixel.abort`, `>pixel.source=local|avatar`, `>pixel.on|off`, plus `zh-HK` translations for Settings → Avatar (`公仔造型`).

- [ ] **Step 1:** Add `CONFIG_MUSE_AVATAR_SYNC=y` and `CONFIG_MUSE_PIXEL_AVATAR=y` to `esp32/devices/sdkconfig.muse-hk-workshop` (keep `CONFIG_MUSE_AVATAR_ANIMATIONS` unset).
- [ ] **Step 2:** Require both flags in `REQUIRED_EXACT` inside `esp32/tools/verify_175c_safety.py` and update `esp32/tests/test_verify_175c_safety.py` synthetic fixtures + negative test.
- [ ] **Step 3:** Add `zh-HK` translations for `Avatar` / `AVATAR` (`公仔造型`), `Source` (`來源`), `Built-in` (`內建造型`), `My Muse` (`我的 Muse`), `Local Pixel Pack` (`自訂像素造型`), `Ready` (`已就緒`), `No matching pixel pack` (`尚未安裝自訂造型`), `Refresh now` (`立即重新整理`), `Clear saved avatar` (`清除已儲存造型`), `Could not save avatar source` (`無法儲存造型來源`) in `hk_gadget_ui.yaml` and regenerate/update `muse_lang_zh_hk.inc`.
- [ ] **Step 4:** Verify `python esp32/tools/hk_l10n/verify_zh_hk_glyphs.py` and `python -m unittest esp32/tests/test_verify_175c_safety.py esp32/tests/test_muse_lang_hk.py`.
- [ ] **Step 5:** Commit on `main`.

---

### Task 2: Pure JS `MSPIX01` / `MSPIX02` Compiler & Quantizer (`web-flasher/avatar-pack.js`)

**Files:**
- Create: `web-flasher/avatar-pack.js`
- Create: `web-flasher/tests/avatar-pack.test.mjs`

**Interfaces:**
- Produces:
  - `MAX_PACK_BYTES = 65536`, `ACTION_IDS` (`idle:0, listening:1, thinking:2, working:3, speaking:4, happy:5, tap:6, boot:7, error:8, off:9`)
  - `crc32(bytes: Uint8Array) -> number`
  - `rgb888To565(r, g, b) -> number`
  - `removeWhiteBackground(rgba: Uint8ClampedArray|Uint8Array, width, height) -> Uint8ClampedArray`
  - `quantizeFrame(rgba, width, height, { maxColors = 24, dither = false }) -> { palette: Uint16Array, indices: Uint8Array, alpha: Uint8Array }`
  - `encodeMspix01({ width, height, rgba, maxColors = 24, dither = false, removeWhite = false, sourceKey = null }) -> Uint8Array`
  - `encodeMspix02({ width, height, actions, maxColors = 24, dither = false, sourceKey = null }) -> Uint8Array`
  - `bindPack(pack: Uint8Array, pairingKeyHex: string) -> Uint8Array`

- [ ] **Step 1:** Implement `avatar-pack.js` matching `protocols/PIXEL_AVATAR.md` byte-for-byte.
- [ ] **Step 2:** Write `tests/avatar-pack.test.mjs` testing CRC32 vectors, conservative white-background removal (removes edge white, preserves enclosed white), `encodeMspix01`, `encodeMspix02`, `bindPack`, size-cap rejection, and cross-validation against upstream Python `avatar_pixel.validate_pack()`.
- [ ] **Step 3:** Run `node --test tests/avatar-pack.test.mjs` (100% PASS).
- [ ] **Step 4:** Commit on `main`.

---

### Task 3: 5 Virtual Pets & Stackable Wardrobe (`web-flasher/avatar-pets.js`)

**Files:**
- Create: `web-flasher/avatar-pets.js`
- Create: `web-flasher/tests/avatar-pets.test.mjs`

**Interfaces:**
- Consumes: `encodeMspix02`, `ACTION_IDS` from `./avatar-pack.js`
- Produces:
  - `PET_SIZE = 48`
  - `PETS` (`cat`, `panda`, `shiba`, `red_panda`, `astronaut`)
  - `HATS` (`none`, `bucket`, `crown`, `catears`, `santa`)
  - `WEARS` (`none`, `shades`, `glasses`, `bowtie`, `scarf`)
  - `PALETTES` (`classic`, `sakura`, `mint`, `cyber`)
  - `PREVIEW_ACTIONS` (`idle`, `listening`, `thinking`, `speaking`, `tap`)
  - `renderPetActions({ pet, hat, wear, palette }) -> [{ actionId, name, loop, frames: [{ rgba: Uint8ClampedArray, durationMs: number }] }]`
  - `compilePetPack({ pet, hat, wear, palette, maxColors = 24 }) -> { pack: Uint8Array, actions }`

- [ ] **Step 1:** Implement clean procedural 48×48 pixel art for all 5 pets (經典小貓, 熊貓 BB, 柴犬阿柴, 小熊貓／九節狼, 小太空人), 5 hats, 5 eyewear/neckwear items, 4 color palettes, and 5 animated states (12 frames total, ~56 KB < 64 KB).
- [ ] **Step 2:** Write `tests/avatar-pets.test.mjs` verifying ALL 5 pets and accessory combinations compile to valid `MSPIX02` packs `<= 65,536` bytes passing upstream Python `avatar_pixel.validate_pack()`.
- [ ] **Step 3:** Run `node --test tests/avatar-pets.test.mjs` (100% PASS).
- [ ] **Step 4:** Commit on `main`.

---

### Task 4: Web Serial Local Pixel Pack Installer (`web-flasher/avatar-upload.js`)

**Files:**
- Create: `web-flasher/avatar-upload.js`
- Create: `web-flasher/tests/avatar-upload.test.mjs`

**Interfaces:**
- Consumes: `bindPack` from `./avatar-pack.js`, `LocalizedError` from `./i18n.js`
- Produces:
  - `CHUNK_BYTES = 600`
  - `bytesToBase64(bytes: Uint8Array) -> string`
  - `class AvatarUploadSession`:
    - `connect({ openTimeoutMs })`
    - `installLocalPack(packBytes, { onProgress })`
    - `restoreBuiltIn()`
    - `close()`

- [ ] **Step 1:** Implement `AvatarUploadSession` with USB boot-reset handling (`rst:0x` / `ESP-ROM:` -> wait for `muse: ready:`), `>pixel.local.assets` key fetch (clear localized error on `identity_unavailable`), `bindPack`, `>pixel.local.begin`, 600 B `>pixel.chunk` loop with progress callback, `>pixel.commit` (30s timeout), `>pixel.source=local`, `>pixel.on`, automatic `>pixel.abort` on error, and `restoreBuiltIn()`.
- [ ] **Step 2:** Write `tests/avatar-upload.test.mjs` covering full install happy path, boot-reset wait, `identity_unavailable` error, mid-chunk failure triggering `>pixel.abort`, and `restoreBuiltIn()`.
- [ ] **Step 3:** Run `node --test tests/avatar-upload.test.mjs` (100% PASS).
- [ ] **Step 4:** Commit on `main`.

---

### Task 5: Step 5 "Muse 造型工坊" UI + Step 3 Key-Switch Warning + CI & Live Deploy

**Files:**
- Modify: `web-flasher/index.html`
- Modify: `web-flasher/style.css`
- Modify: `web-flasher/page.js`
- Modify: `web-flasher/i18n.js`
- Modify: `web-flasher/tests/voice-config.test.mjs`

- [ ] **Step 1:** Add Step 5 (`#step-avatar`) in `index.html` + responsive circular AMOLED preview styles in `style.css` (zero inline scripts/handlers, strict CSP intact).
- [ ] **Step 2:** Wire interactive preview animation loop, Pet Wardrobe dropdowns, DIY Image drag-and-drop/file picker (Canvas contain/cover framing, 64/96 profile, 24/48/64 colors, dither, white-background removal), Install/Restore/Download `.mspix` handlers with `portBlocked()` mutex in `page.js`.
- [ ] **Step 3:** Add Step 3 provider-switch inline warning in `page.js` + `i18n.js` when switching `#voice-tts` away from `lastVoiceStatus.tts` with an empty `#voice-tts-key`.
- [ ] **Step 4:** Add full `zh-HK` / `en` / `ja` strings in `i18n.js` and verify ALL Node tests (`voice-config`, `avatar-pack`, `avatar-pets`, `avatar-upload`, `i18n`, `vendor`, `page-*`) and Python tests pass.
- [ ] **Step 5:** Commit, push to `origin main`, watch CI (`verify`, `build-175c` `SAFETY PASS`, `deploy-pages`), and verify live GitHub Pages URL.
