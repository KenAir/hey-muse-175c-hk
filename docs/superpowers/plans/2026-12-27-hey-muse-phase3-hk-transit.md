# Phase 3 Hong Kong Real-Time Transit Implementation Plan

> **For agentic workers:** Execute task-by-task with TDD verification, clean commits, and CI safety gates. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Deliver a real-time Hong Kong transit ETA experience (KMB, Citybus, MTR) on Waveshare ESP32-S3-Touch-AMOLED-1.75C Screen 4 with 2 commute profiles (8 slots), on-device bus/MTR editor, Cantonese voice query (`🎙️ 問車`) & readout (`🔊 報站`), and Web Flasher Step 6 with all-HK search and browser-local nearby-stop finder.

**Architecture:** A self-contained `esp32/components/muse_hk_transit` ESP-IDF component (host-testable pure C core + PSRAM HTTPS worker + 466×466 LVGL Screen 4 + wired-USB console) paired with minimal guarded hooks in `muse_ui.c`, `muse_ble.c`, `muse_voice.c`, and `muse_chat_session.cpp`, plus a same-origin `web-flasher/transit-index.json` consumed lazily by Web Flasher Step 6 (`web-flasher/transit-config.js`).

**Tech Stack:** ESP-IDF v6.0.3 (C11/C++20, LVGL 9, cJSON, esp_http_client, NVS), Python 3 (index builder + C11 ASan/UBSan host tests), Vanilla ES Module JavaScript + Node `node:test`.

## Global Constraints

- Zero eFuse writes (`CONFIG_SECURE_BOOT`, `CONFIG_SECURE_FLASH_ENC_ENABLED`, `CONFIG_NVS_ENCRYPTION` unset).
- Zero edits to `esp32/partitions_muse.csv` (canonical LF SHA-256 `f6de2025523186e7f5a371cfbb2d2bf8ca61bf040339b2b230f8b54bb87c9718`), board HAL, PMU, or bootloader.
- `app.bin` strictly `< 3,932,160` bytes (`4 MiB - 256 KiB` headroom).
- All ESP32 dynamic transit buffers (`> 512 B`) and worker stack allocated in PSRAM (`MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT`); `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` preserved.
- Wired-USB console commands strictly enforce `MUSE_LINE_WIRED` and output via `stdout` VFS (`fwrite` + `fflush`).
- Web Flasher keeps strict CSP (`script-src 'self'; connect-src 'self'`), untouched `web-flasher/vendor/esp-web-tools/`, and full `zh-HK`/`en`/`ja` i18n parity.
- Native PowerShell 7 on Windows; all Python files use `encoding="utf-8"`.

---

### Task 1: All-HK Static Transit Index Generator & Verified Dataset

**Files:**
- Create: `esp32/tools/hk_transit/build_transit_index.py`
- Create: `web-flasher/transit-index.json`
- Test: `web-flasher/tests/transit-index.test.mjs` (bundled in Task 5 or validated immediately via Python self-check)

**Interfaces:**
- Produces `web-flasher/transit-index.json` with schema version `1`:
  - `v`: `1`
  - `generated`: ISO-8601 UTC date string
  - `stops`: `{ "<id>": ["<name_tc>", lat4, lng4] }` (KMB & CTB stops; CTB keys prefixed `"C:"` only if collision — note KMB IDs are 16-hex, CTB IDs are 6-digits, so they are naturally disjoint!)
  - `routes`: `[[op, route, dir, svc, orig_tc, dest_tc, [stop_id, ...]], ...]` where `op` is `"K"` (KMB) or `"C"` (Citybus), `dir` is `"O"` or `"I"`, `svc` is `"1"` (or `""` for CTB).
  - `mtr`: `[{ "code": "KTL", "name": "觀塘綫", "color": "#00A651", "stations": [["WHA", "黃埔", 22.3051, 114.1895], ...] }, ...]` (all 10 DATA.GOV.HK MTR lines).

- [ ] **Step 1:** Implement `esp32/tools/hk_transit/build_transit_index.py` fetching KMB bulk endpoints (`/route/`, `/stop/`, `/route-stop/`), Citybus endpoints (`/route/CTB` + concurrent `/route-stop/CTB/{r}/{dir}` + `/stop/{id}`), and verified 10-line MTR table with WGS-84 coordinates.
- [ ] **Step 2:** Run `build_transit_index.py` to generate `web-flasher/transit-index.json`, verify counts (KMB routes > 1,000, CTB routes > 300, MTR lines == 10, stops with valid HK coordinates `22.1 <= lat <= 22.6`, `113.8 <= lng <= 114.5`), and capture real verified `stop_id`s for the 8 out-of-box HK demo defaults.
- [ ] **Step 3:** Commit `build_transit_index.py` and `web-flasher/transit-index.json`.

---

### Task 2: `muse_hk_transit` Core Firmware Component (MTR DB, NVS Config, Parser, Console) + Host C11 ASan/UBSan Tests

**Files:**
- Create: `esp32/components/muse_hk_transit/Kconfig`
- Create: `esp32/components/muse_hk_transit/CMakeLists.txt`
- Create: `esp32/components/muse_hk_transit/include/hk_transit_types.h`
- Create: `esp32/components/muse_hk_transit/include/hk_transit_mtr_db.h`
- Create: `esp32/components/muse_hk_transit/include/hk_transit_config.h`
- Create: `esp32/components/muse_hk_transit/include/hk_transit_parse.h`
- Create: `esp32/components/muse_hk_transit/include/hk_transit_console.h`
- Create: `esp32/components/muse_hk_transit/hk_transit_mtr_db.c`
- Create: `esp32/components/muse_hk_transit/hk_transit_config.c`
- Create: `esp32/components/muse_hk_transit/hk_transit_parse.c`
- Create: `esp32/components/muse_hk_transit/hk_transit_console.c`
- Test: `esp32/tests/test_hk_transit.py`

**Interfaces:**
- Produces:
  - `hk_mtr_line_count()`, `hk_mtr_line_at()`, `hk_mtr_resolve_direction()`, `hk_mtr_station_name()`
  - `hk_transit_config_init()`, `hk_transit_config_get_profile()`, `hk_transit_config_set_profile()`, `hk_transit_config_get_slot()`, `hk_transit_config_set_slot()`, `hk_transit_config_reset_defaults()`, `hk_transit_slot_serialize()`, `hk_transit_slot_parse()`
  - `hk_transit_parse_iso8601_utc()`, `hk_transit_parse_kmb_eta()`, `hk_transit_parse_ctb_eta()`, `hk_transit_parse_mtr_eta()`, `hk_transit_parse_kmb_route_dir()`, `hk_transit_parse_ctb_route_dir()`, `hk_transit_parse_route_stops()`, `hk_transit_parse_stop_name()`, `hk_transit_format_speech()`, `hk_transit_match_voice_query()`
  - `hk_transit_console_command()`

- [ ] **Step 1:** Write the pure C headers and implementations (`hk_transit_mtr_db.c`, `hk_transit_config.c`, `hk_transit_parse.c`, `hk_transit_console.c`) supporting `#ifdef HK_HOST_TEST` without FreeRTOS/NVS.
- [ ] **Step 2:** Write `esp32/tests/test_hk_transit.py` compiling the real C modules with `cc -fsanitize=address,undefined` (matching `test_hk_voice_config.py`) and verifying every parser, MTR branch resolver, NVS codec, speech formatter, voice intent matcher, and >256 B `@transit` JSON console path.
- [ ] **Step 3:** Verify C syntax/compile cleanly and verify all HK transit UI glyphs exist in `muse_font_cjk_16` + `muse_font_hk_16`.
- [ ] **Step 4:** Commit Task 2.

---

### Task 3: PSRAM Network Worker, Round-AMOLED Screen 4 UI, On-Device Editor & Voice Dictation Integration

**Files:**
- Create: `esp32/components/muse_hk_transit/include/hk_transit.h`
- Create: `esp32/components/muse_hk_transit/include/hk_transit_net.h`
- Create: `esp32/components/muse_hk_transit/hk_transit_net.c`
- Create: `esp32/components/muse_hk_transit/hk_transit_ui.c`
- Create: `esp32/components/muse_hk_transit/hk_transit.c`
- Modify: `esp32/components/muse/muse_ble.h`, `esp32/components/muse/muse_ble.c`
- Modify: `esp32/components/muse/muse_ui.c`, `esp32/components/muse/muse_ui.h` (if needed)
- Modify: `esp32/components/muse/muse_chat_session.cpp`
- Modify: `esp32/components/muse/muse_voice.h`, `esp32/components/muse/muse_voice.c`
- Modify: `esp32/main/CMakeLists.txt`, `esp32/main/muse_glue.c`
- Modify: `esp32/devices/sdkconfig.muse-hk-workshop`
- Modify: `esp32/tools/verify_175c_safety.py`, `esp32/tests/test_verify_175c_safety.py`

**Interfaces:**
- `muse_ble_add_wired_cmd_hook(muse_ble_wired_cmd_fn fn)` (max 4 hooks; keeps `muse_ble_set_wired_cmd_hook`).
- `muse_voice_request_dictation(muse_voice_dictate_cb_t cb, uint32_t max_ms)` & `muse_voice_stop_dictation(void)`.
- `hk_transit_init()`, `hk_transit_ui_build(lv_obj_t *parent)`, `hk_transit_ui_set_visible(bool visible)`, `hk_transit_ui_in_subpage(void)`.

- [ ] **Step 1:** Implement `hk_transit_net.c` (single PSRAM worker task, serialized `esp_http_client` with `esp_crt_bundle_attach`, Keep-Alive 5-stop paginated bus lookup, active-profile ETA refresh, and voice-query refresh+speak).
- [ ] **Step 2:** Implement `hk_transit_ui.c` (466×466 round AMOLED Screen 4: profile toggle, 4 route cards, MTR quick flip, tap-to-speak, action bar, voice query overlay, and on-device MTR/Bus route editor subpages) and `hk_transit.c`.
- [ ] **Step 3:** Wire minimal guarded hooks in `muse_ble.c`, `muse_ui.c` (5 tiles, `PAGE_DOTS = 5`, bit-packed `s_shown_page` fix, `muse_ui_goto("transit")`), `muse_chat_session.cpp` (Gemini `ext_stt` support in `dictate_begin`), `muse_voice.c` (dictation runner), `muse_glue.c`, `esp32/main/CMakeLists.txt`, `sdkconfig.muse-hk-workshop`, and `verify_175c_safety.py`.
- [ ] **Step 4:** Run local Python safety tests (`test_verify_175c_safety`, `test_muse_lang_hk`) and check all C files cleanly.
- [ ] **Step 5:** Commit Task 3.

---

### Task 4: Web Flasher Step 6 (`#step-transit`), Nearby-Stop Geolocation & Workflow Updates

**Files:**
- Create: `web-flasher/transit-config.js`
- Create: `web-flasher/tests/transit-config.test.mjs`
- Modify: `web-flasher/index.html`
- Modify: `web-flasher/page.js`
- Modify: `web-flasher/i18n.js`
- Modify: `.github/workflows/waveshare-175c.yml`
- Modify: `.github/workflows/esp32.yml`

**Interfaces:**
- Exports from `web-flasher/transit-config.js`:
  - `haversineMeters(lat1, lng1, lat2, lng2)`
  - `findNearbyStops(index, lat, lng, radiusMeters, limit)`
  - `searchTransitRoutes(index, { op, query, limit })`
  - `resolveMtrDirection(mtrLine, origCode, destCode)`
  - `parseTransitStatusLine(line)`
  - `formatTransitSlotCmd(idx, slot)`
  - `readTransitConfig(port, opts)`, `writeTransitConfig(port, cfg, opts)`, `speakTransitTest(port, opts)`, `resetTransitDefaults(port, opts)`

- [ ] **Step 1:** Implement `web-flasher/transit-config.js` with pure functions + Web Serial transport (reusing `device-settings.js` patterns & secret-safe logger).
- [ ] **Step 2:** Wire Step 6 (`#step-transit`) into `web-flasher/index.html`, `web-flasher/page.js` (shared USB port lock with Steps 2–5), and `web-flasher/i18n.js` (`zh-HK`, `en`, `ja` parity).
- [ ] **Step 3:** Update `.github/workflows/waveshare-175c.yml` and `.github/workflows/esp32.yml` to copy `web-flasher/transit-index.json` into `site/` and run `tests.test_hk_transit`.
- [ ] **Step 4:** Write and run `web-flasher/tests/transit-config.test.mjs` + all existing `web-flasher/tests/*.test.mjs`.
- [ ] **Step 5:** Commit Task 4.

---

### Task 5: Full CI Verification, Safety Gate Audit & Live GitHub Pages Verification

- [ ] **Step 1:** Push `main` to `origin` (`KenAir/hey-muse-175c-hk`).
- [ ] **Step 2:** Monitor GitHub Actions `Waveshare 1.75C HK firmware & Pages` until ALL 3 jobs (`verify`, `build-175c` with Gate 2 `SAFETY PASS` and `app.bin < 3,932,160 B`, and `deploy-pages`) are GREEN. Fix any compiler warnings/errors or test failures immediately.
- [ ] **Step 3:** Verify live GitHub Pages (`https://kenair.github.io/hey-muse-175c-hk/`), including `build.json`, `transit-index.json` HTTP 200, Step 6 DOM elements, strict CSP, and manifest commit SHA.
- [ ] **Step 4:** Present concise verification report and real-hardware testing guide for `COM7`.
