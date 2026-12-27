# Phase 3 Design Spec: Hong Kong Real-Time Transit Panel, On-Device Editor, Voice Query & Web Flasher Step 6

**Date:** 2026-12-27  
**Target Hardware:** Waveshare ESP32-S3-Touch-AMOLED-1.75C (`303a:1001`, 466×466 round AMOLED, 32 MB Flash, 8 MB Octal PSRAM)  
**Repository:** `KenAir/hey-muse-175c-hk` (branch `main`, based on Phase 2 `8aa539d`)

---

## 1. Goals & Scope

Add a Hong Kong real-time public transport ETA experience designed for daily commuting and the Unwire 10-person Cantonese Hey Muse workshop:

1. **Dedicated 4th Horizontal Swipe Screen (`s_transit`)** between Home and Settings (`Latest Reply ↔ Status ↔ Home ↔ 香港交通 ↔ Settings`, `PAGE_DOTS = 5`):
   - Supports **2 commute profiles × 4 route slots = 8 bookmarks** (`☀️ 返工組` & `🌙 放工組`) with 1-tap switching on the watch screen.
   - Pre-populated with verified Hong Kong out-of-box demo stops (Mong Kok / Central / Kwun Tong / Tsim Sha Tsui) so flashed devices immediately show live arrival times once Wi-Fi connects.
   - Connects directly over HTTPS to official **DATA.GOV.HK** open data APIs (zero API keys required):
     - **KMB (`data.etabus.gov.hk`)**
     - **Citybus (`rt.data.gov.hk/v2/transport/citybus`)**
     - **MTR (`rt.data.gov.hk/v1/transport/mtr/getSchedule.php`)**
   - Displays live countdowns (`即將到達`, `3 分`, `11 分`), platform/remark hints, tap-card single-route Cantonese speech readout, 1-tap MTR `UP ⇄ DOWN` direction flip, and bottom action bar (`🔄 更新`, `🎙️ 問車`, `🔊 報站`, `⚙️ 編輯`).
2. **On-Device Route Editor (No Computer Needed):**
   - **Bus (KMB / Citybus):** Custom round-screen keypad (`0–9` + HK bus suffix letters `A B C D E F H K M N P R S T W X`), live direction fetch (`orig_tc → dest_tc`), and Keep-Alive paginated stop picker (5 stops per page, ~0.8–1.5 s/page) so zero bulk stop tables bloat ESP32 Flash.
   - **MTR (Origin → Destination):** Compact built-in static database (~4 KB Flash) covering all 10 DATA.GOV.HK MTR lines and ~98 stations in geographic order; user picks Line → Origin Station → Destination Station, automatically computing `UP`/`DOWN` direction and branch filter (`LHP`/`POA` on TKL, `LOW`/`LMC` on EAL).
3. **Screen-4 Cantonese Voice Query (`🎙️ 問車`):**
   - Uses upstream `CONFIG_MUSE_DICTATION_FIELD=y` (`muse_dictate_begin()` + `muse_dictation_text()`, extended in `muse_chat_session.cpp` to also support `ext_stt_provider()` when Gemini STT is selected) orchestrated safely inside `voice_task` (`muse_voice_request_dictation()`).
   - Strictly scoped to the Screen-4 `🎙️ 問車` button: normal Home-screen conversations continue untouched into the user's Muse main chat history, while Screen-4 transit voice queries never pollute Muse chat history and answer live ETAs in Cantonese via `muse_chat_speak_local()` (`hk_tts_router`).
4. **Web Flasher Step 6 (`#step-transit`) & All-HK Static Index (`web-flasher/transit-index.json`):**
   - Offline generator (`esp32/tools/hk_transit/build_transit_index.py`) fetches official KMB, Citybus, and MTR routes/stops with 4-decimal WGS-84 coordinates (~11 m accuracy) into same-origin `web-flasher/transit-index.json`.
   - Step 6 manages both profiles (8 slots) with:
     - Instant route/stop/operator search (KMB / Citybus / MTR origin→dest).
     - **「📍 瀏覽器搵附近車站」** using browser-local `navigator.geolocation.getCurrentPosition()` + pure JS Haversine scan (< 5 ms, `300m / 500m / 1km` radius, accuracy notice when `> 500m`, zero external network calls, strict CSP `connect-src 'self'` preserved).
     - Web Serial read (`>transit.status`), write (`>transit.slot=...`, `>transit.profile=...`), live Cantonese readout test (`>transit.goto`, `>transit.speak`), and demo reset (`>transit.reset`).

---

## 2. Non-Negotiable Hardware Safety Invariants

- **ZERO eFuse writes:** `CONFIG_SECURE_BOOT`, `CONFIG_SECURE_FLASH_ENC_ENABLED`, `CONFIG_NVS_ENCRYPTION` stay unset.
- **ZERO partition or HAL changes:** `esp32/partitions_muse.csv` keeps canonical LF SHA-256 `f6de2025523186e7f5a371cfbb2d2bf8ca61bf040339b2b230f8b54bb87c9718`. No edits to PMU, AMOLED driver, GPIO, or bootloader.
- **App size ceiling:** `app.bin` strictly `< 3,932,160` bytes (`4 MiB - 256 KiB` headroom).
- **PSRAM memory discipline:** All HTTP buffers, JSON scratchpads, stop-page caches, and the transit worker task stack live in 8 MB Octal PSRAM (`MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT`); `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` remains enabled; single worker serializes all TLS sockets.
- **Wired-USB security & CSP:** Console commands strictly enforce `MUSE_LINE_WIRED` and use `stdout` VFS (`fwrite` + `fflush`) to avoid the 256 B USB-JTAG TX ring cap. Web Flasher keeps strict CSP (`script-src 'self'; connect-src 'self'`) and untouched `web-flasher/vendor/esp-web-tools/`.

---

## 3. Component & File Architecture

### New Firmware Component: `esp32/components/muse_hk_transit/`
- `Kconfig`: `CONFIG_MUSE_HK_TRANSIT` (depends on `MUSE_ENABLED`).
- `CMakeLists.txt`: registers sources under `CONFIG_MUSE_HK_TRANSIT`.
- `include/hk_transit.h`: public init (`hk_transit_init()`), UI build (`hk_transit_ui_build()`), visibility/subpage hooks (`hk_transit_ui_set_visible()`, `hk_transit_ui_in_subpage()`).
- `include/hk_transit_types.h`: `hk_transit_op_t`, `hk_transit_slot_t`, `hk_transit_eta_t`, `hk_transit_dir_info_t`, `hk_transit_stop_item_t`.
- `hk_transit_mtr_db.c` / `include/hk_transit_mtr_db.h`: static 10-line, ~98-station HK MTR geographic table + origin→dest direction & branch resolver + station TC name lookup.
- `hk_transit_config.c` / `include/hk_transit_config.h`: NVS (`"hk_transit"`) load/save for active profile (`0|1`) + 8 slots (`"s0"`..`"s7"`), strict validation, out-of-box HK demo defaults.
- `hk_transit_parse.c` / `include/hk_transit_parse.h`: pure C (host-testable under ASan/UBSan) zero-clock ISO-8601 delta parser (`eta - data_timestamp`), KMB/CTB/MTR ETA JSON parsers, KMB/CTB route/stop JSON parsers, Cantonese speech formatter (`<= 480` UTF-8 bytes), and Cantonese voice query intent matcher.
- `hk_transit_console.c` / `include/hk_transit_console.h`: wired-USB `transit.*` command handler (`transit.status`, `transit.profile`, `transit.slot`, `transit.reset`, `transit.refresh`, `transit.speak`, `transit.goto`) emitting `@transit {...}\n` via `stdout` VFS.
- `hk_transit_net.c` / `include/hk_transit_net.h`: single PSRAM-backed worker task serializing HTTPS calls (`esp_http_client` + `esp_crt_bundle_attach`) for active-profile ETA refresh, on-device bus route direction lookup, Keep-Alive 5-stop paginated lookup, and voice-triggered refresh+speak.
- `hk_transit_ui.c`: 466×466 round-AMOLED LVGL Screen 4 (main 4-card dashboard + profile toggle + action bar + voice query overlay + on-device MTR & Bus editor subpages).
- `hk_transit.c`: glue initializing config, net worker, wired-USB console hook, and playback/UI callbacks.

### Minimal Upstream Integration Edits
- `esp32/components/muse/muse_ble.h` & `muse_ble.c`: support up to 4 wired-USB command hooks (`muse_ble_add_wired_cmd_hook`, keeping `muse_ble_set_wired_cmd_hook` compatible).
- `esp32/components/muse/muse_ui.c`: add `s_transit` tile (`CONFIG_MUSE_HK_TRANSIT`) between `s_face` and `s_settings`, raise `PAGE_DOTS` to 5, fix bit-packed `s_shown_page` (`dot << 3`) so 5 dots never collide with `locked`/`bench`, lock horizontal swipe while `hk_transit_ui_in_subpage()`, keep Screen 4 open during active viewing/editing, add `muse_ui_goto("transit")`.
- `esp32/components/muse/muse_chat_session.cpp`: allow `dictate_begin()` to also work when `ext_stt_provider()` (Gemini STT) is enabled, settling the transcript via `s_dict_text` + `MUSE_CHAT_EV_DONE`.
- `esp32/components/muse/muse_voice.h` & `muse_voice.c`: add `muse_voice_request_dictation()` & `muse_voice_stop_dictation()` (`CONFIG_MUSE_DICTATION_FIELD`) running a short bounded mic dictation turn inside `voice_task` (with 1 s silence auto-stop & 4.5 s cap).
- `esp32/main/CMakeLists.txt` & `esp32/main/muse_glue.c`: require `muse_hk_transit` and call `hk_transit_init()` before `muse_app_run()`.
- `esp32/devices/sdkconfig.muse-hk-workshop`: enable `CONFIG_MUSE_HK_TRANSIT=y` and `CONFIG_MUSE_DICTATION_FIELD=y`.

### Data Index, Web Flasher Step 6 & CI
- `esp32/tools/hk_transit/build_transit_index.py`: generates `web-flasher/transit-index.json` (KMB + Citybus + MTR with 4-decimal WGS-84 coordinates).
- `web-flasher/transit-config.js`: lazy loader for `./transit-index.json`, Haversine nearby-stop finder, route/stop/MTR search helpers, `@transit` wire protocol serializer/parser, and Web Serial read/write/speak controller.
- `web-flasher/index.html`, `web-flasher/page.js`, `web-flasher/i18n.js`: Step 6 UI (`#step-transit`) with 2-profile 8-slot editor, search, `📍 搵附近車站`, and shared USB port lock; full `zh-HK`/`en`/`ja` i18n parity.
- `.github/workflows/waveshare-175c.yml` & `.github/workflows/esp32.yml`: copy `web-flasher/transit-index.json` into `site/` and run `tests.test_hk_transit` in `verify`.
- `esp32/tools/verify_175c_safety.py` & `esp32/tests/test_verify_175c_safety.py`: require `CONFIG_MUSE_HK_TRANSIT=y` and `CONFIG_MUSE_DICTATION_FIELD=y`.
