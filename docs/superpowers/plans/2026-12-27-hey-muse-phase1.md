# Hey Muse Waveshare 1.75C 港式繁中工作坊版（Phase 1）Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build and deploy a personal `Waveshare ESP32-S3-Touch-AMOLED-1.75C`-only GitHub fork + GitHub Pages Web Flasher and unified ESP-IDF v6.0.3 firmware featuring runtime Traditional Chinese (HK)/English UI switching, Cantonese Gemini STT, and multi-provider Cantonese TTS (Fish Audio / Azure / OpenAI-compat Relay / Silent) configured via NVS over Web Serial.

**Architecture:** Fork `meta/muse-gadget-sdk` (`main`) into `v:\MCP\Cursor\Hey-Muse\repo` (`origin` = `KenAir/hey-muse-175c-hk`, `upstream` = `meta/muse-gadget-sdk`). Isolate all custom voice/config/console logic in a dedicated ESP-IDF component `esp32/components/muse_hk_voice/` with 5 minimal upstream hooks (`muse_stt.h` + `muse_chat_session.cpp`, `muse_app.c`, `muse_ble.c`, `muse_lang.c`, `muse_settings_ui.c`). Build a single unified 1.75C firmware in GitHub Actions (`espressif/idf:v6.0.3`) gated by a strict anti-brick safety verifier, and publish the streamlined bilingual 4-step Web Flasher to GitHub Pages.

**Tech Stack:** ESP-IDF `v6.0.3` (ESP32-S3, FreeRTOS, LVGL 9.6, `esp_http_client`, `cJSON`, `nvs_flash`), C11/C++17, Python 3.12+ (`unittest`, `LocAI` from `V:\MCP\Cursor\GameLocalization_Framework`), Node.js (`node:test`), ESP Web Tools `10.4.0` (vendored), GitHub Actions + GitHub Pages, Windows 11 PowerShell 7 (`pwsh`).

## Global Constraints

- **Target Hardware:** `Waveshare ESP32-S3-Touch-AMOLED-1.75C` (`CONFIG_IDF_TARGET="esp32s3"`, `CONFIG_MUSE_BOARD_WAVESHARE_S3_175C=y`, `CONFIG_ESPTOOLPY_FLASHSIZE="32MB"`, USB VID:PID `303a:1001`).
- **Zero Irreversible eFuse Operations:** `CONFIG_SECURE_BOOT`, `CONFIG_SECURE_FLASH_ENC_ENABLED`, and `CONFIG_NVS_ENCRYPTION` MUST remain unset; never invoke `espefuse.py`.
- **Zero Hardware HAL / Partition Edits:** Do not modify Waveshare 1.75C board drivers, AXP2101 PMU code, AMOLED panel init, GPIO pin maps, bootloader, or `esp32/partitions_muse.csv` (`nvs` 48 KB @ `0x11000`, `ota_0` 4 MB @ `0x20000`, `ota_1` 4 MB @ `0x420000`).
- **App Binary Headroom:** Built `app.bin` MUST be strictly `< 3,932,160` bytes (4 MB `ota_0` minus 256 KB headroom).
- **PSRAM-First Allocation:** `muse_hk_voice` audio buffers (15 s 16 kHz PCM16 WAV <= 480 KB, TTS MP3 ring buffer = 64 KB), HTTP/JSON payloads, worker task stacks, and mbedTLS dynamic allocations (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`) MUST use PSRAM (`MALLOC_CAP_SPIRAM`) to protect Internal DMA RAM (>= 16 KB required by Home Link).
- **Zero Secret Leakage:** Never compile API keys or SDK tokens into firmware; allow `ui_lang` and `voice.*` writes ONLY on `MUSE_LINE_WIRED` (USB); mask `voice.stt_key`, `voice.tts_key`, and `sdk_token` in both device logs (`muse_ble.c`) and Web Flasher logs (`flasher-core.js`); preserve `Content-Security-Policy` `connect-src 'self'` and `script-src 'self'` in `web-flasher/index.html`.
- **Windows PowerShell Hygiene:** All local commands use native `pwsh` syntax; all Python file I/O uses `encoding="utf-8"`.
- **Hardware Gate:** Never flash real hardware until Gate 1 (host + flasher tests), Gate 2 (CI ESP-IDF build + `verify_175c_safety.py`), and Gate 3 (full flash backup of the existing working 1.75C) all succeed.

---

## File Structure Map

| Path (relative to `v:\MCP\Cursor\Hey-Muse\repo\`) | Responsibility |
| :--- | :--- |
| `esp32/devices/sdkconfig.muse-hk-workshop` | Unified 1.75C workshop Kconfig fragment (bilingual UI, HK voice, tap-to-interrupt, PSRAM mbedTLS, explicit anti-eFuse off). |
| `esp32/tools/verify_175c_safety.py` | Build-time anti-brick safety gate verifying `sdkconfig`, `flasher_args.json`, partition table checksum, and `app.bin` size. |
| `esp32/tests/test_verify_175c_safety.py` | Known-bad + known-good test suite for `verify_175c_safety.py`. |
| `esp32/components/muse_hk_voice/CMakeLists.txt` | ESP-IDF component registration for `muse_hk_voice`. |
| `esp32/components/muse_hk_voice/Kconfig` | `CONFIG_MUSE_HK_VOICE` Kconfig symbol. |
| `esp32/components/muse_hk_voice/include/hk_voice_presets.h` | Default Cantonese voice IDs (Fish Audio / Azure `zh-HK`) and default models (`s3-pro`, `gemini-2.5-flash-lite`). |
| `esp32/components/muse_hk_voice/include/hk_voice_config.h` | Thread-safe NVS config struct (`hk_voice_cfg_t`) and getters/setters API. |
| `esp32/components/muse_hk_voice/hk_voice_config.c` | NVS (`hk_voice` namespace) persistence, URL/field validation, atomic snapshot reads. |
| `esp32/components/muse_hk_voice/include/hk_console.h` | Wired-USB serial command handler declaration (`hk_console_command`). |
| `esp32/components/muse_hk_voice/hk_console.c` | Handles `ui_lang`, `voice.status`, `voice.stt`, `voice.stt_key`, `voice.stt_model`, `voice.tts`, `voice.tts_key`, `voice.tts_model`, `voice.tts_voice`, `voice.tts_region`, `voice.tts_url`, `voice.hint`, `voice.test`. |
| `esp32/components/muse_hk_voice/include/hk_tts_format.h` & `hk_tts_format.c` | Pure-C Markdown/URL text sanitizer, 400-byte UTF-8 splitter, Fish/Azure SSML/Relay request builders, SPSC ring buffer. |
| `esp32/components/muse_hk_voice/include/hk_tts_router.h` & `hk_tts_router.c` | `muse_tts_provider_t` implementation with PSRAM worker task, `esp_http_client` MP3 streaming, cancellation, and `hk_tts_test_speak()`. |
| `esp32/components/muse/muse_stt.h` | Symmetric 5-function STT provider hook (`enabled`/`begin`/`audio`/`finish`/`state`/`take_text`/`cancel`). |
| `esp32/components/muse_hk_voice/include/hk_stt_format.h` & `hk_stt_format.c` | Pure-C 16 kHz mono WAV header builder, bounded 15 s PCM accumulator, Gemini `generateContent` JSON builder & response parser. |
| `esp32/components/muse_hk_voice/include/hk_stt_gemini.h` & `hk_stt_gemini.c` | `muse_stt_provider_t` implementation with PSRAM worker task calling Gemini Audio API. |
| `esp32/components/muse/muse_chat_session.cpp` | Minimal hook calling registered `muse_stt_provider_t` -> `post_chat(transcript)` when enabled. |
| `esp32/components/muse/muse_app.c` | Startup call to `hk_voice_init()` registering TTS/STT providers and applying saved `ui_lang`. |
| `esp32/components/muse/muse_ble.c` | Wired-USB dispatch to `hk_console_command()` + secret masking for `voice.stt_key` & `voice.tts_key`. |
| `esp32/components/muse/muse_lang.h` & `muse_lang.c` + `muse_lang_zh_hk.inc` | Runtime `zh_hk`/`en` bilingual lookup + Montserrat -> Noto Sans TC 16px fallback chain. |
| `esp32/components/muse/muse_settings_ui.c` | Compact "Language & Voice" (`語言與語音`) Settings page. |
| `esp32/tools/hk_l10n/` | `hk_gadget_ui.yaml`, `extract_strings.py`, `build_lang_inc.py`, `verify_zh_hk_glyphs.py` integrating `LocAI`. |
| `web-flasher/boards.json` | Trimmed strictly to `muse-waveshare-s3-175c`. |
| `web-flasher/voice-config.js` | Web Serial protocol helper for `>ui_lang`, `>voice.status`, `>voice.*`, `>voice.test`. |
| `web-flasher/flasher-core.js` | Extended `SECRET_KEY_PATTERN` masking `stt_key` / `tts_key`. |
| `web-flasher/i18n.js` | Added complete `zh-HK` locale (default) + `en` toggle. |
| `web-flasher/index.html` & `web-flasher/page.js` | 4-step Workshop UX (Flash -> Token -> Voice Wizard -> Settings/Checklist) + public-MacBook key-clear button. |
| `web-flasher/tests/voice-config.test.mjs` | Node.js unit tests for voice command encoding, `@voice` status parsing, URL checks, and secret redaction. |
| `.github/workflows/waveshare-175c.yml` | Dedicated 3-job CI (Host/L10n/Flasher tests -> ESP-IDF v6.0.3 1.75C build + safety audit -> GitHub Pages deploy). |

---

### Task 1: Upstream Fork Repository, Waveshare 1.75C Overlay & Hardware Safety Audit Gate

**Files:**
- Create: `v:\MCP\Cursor\Hey-Muse\repo` (cloned/forked from `meta/muse-gadget-sdk`)
- Create: `repo/esp32/devices/sdkconfig.muse-hk-workshop`
- Create: `repo/esp32/tools/verify_175c_safety.py`
- Test: `repo/esp32/tests/test_verify_175c_safety.py`

**Interfaces:**
- Produces:
  - Git workspace at `v:\MCP\Cursor\Hey-Muse\repo` with `upstream` = `https://github.com/meta/muse-gadget-sdk.git` and `origin` = `https://github.com/KenAir/hey-muse-175c-hk.git` (public repo).
  - CLI `python esp32/tools/verify_175c_safety.py --sdkconfig <path> --flasher-args <path> --app-bin <path> --partitions <path>` returning exit code `0` on safe build and non-zero with exact violation list otherwise.

- [ ] **Step 1: Fork `meta/muse-gadget-sdk` under `KenAir` and clone into `v:\MCP\Cursor\Hey-Muse\repo`**

Run in `pwsh`:
```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse"
gh repo fork meta/muse-gadget-sdk --fork-name hey-muse-175c-hk --clone=false --default-branch-only
git clone --depth=50 https://github.com/KenAir/hey-muse-175c-hk.git repo
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git remote add upstream https://github.com/meta/muse-gadget-sdk.git
git fetch upstream main --depth=10
git remote -v
```
Expected: `origin` points to `KenAir/hey-muse-175c-hk.git` and `upstream` points to `meta/muse-gadget-sdk.git`.

- [ ] **Step 2: Copy design spec and plan into `repo/docs/superpowers/` and record baseline partition SHA-256**

Run in `pwsh`:
```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse"
New-Item -ItemType Directory -Force "repo\docs\superpowers\specs", "repo\docs\superpowers\plans" | Out-Null
Copy-Item "docs\superpowers\specs\2026-12-27-hey-muse-phase1-design.md" "repo\docs\superpowers\specs\"
Copy-Item "docs\superpowers\plans\2026-12-27-hey-muse-phase1.md" "repo\docs\superpowers\plans\"
(Get-FileHash "repo\esp32\partitions_muse.csv" -Algorithm SHA256).Hash
```
Expected: Prints the exact 64-hex SHA-256 of upstream `esp32/partitions_muse.csv` (record this literal into `verify_175c_safety.py` in Step 5).

- [ ] **Step 3: Write failing tests for `verify_175c_safety.py` (known-bad + known-good samples)**

Create `repo/esp32/tests/test_verify_175c_safety.py`:
```python
from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import verify_175c_safety as verifier


SAFE_SDKCONFIG = "\n".join([
    'CONFIG_IDF_TARGET="esp32s3"',
    "CONFIG_MUSE_BOARD_WAVESHARE_S3_175C=y",
    'CONFIG_ESPTOOLPY_FLASHSIZE="32MB"',
    'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_muse.csv"',
    "# CONFIG_SECURE_BOOT is not set",
    "# CONFIG_SECURE_FLASH_ENC_ENABLED is not set",
    "# CONFIG_NVS_ENCRYPTION is not set",
    "CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y",
    "CONFIG_MUSE_HK_VOICE=y",
    "CONFIG_MUSE_CJK_FONT_NOTO_TC=y",
    "CONFIG_MUSE_WAKEWORD_ENABLE=y",
])

SAFE_FLASHER_ARGS = {
    "extra_esptool_args": {"chip": "esp32s3"},
    "flash_files": {
        "0x0": "bootloader/bootloader.bin",
        "0x10000": "partition_table/partition-table.bin",
        "0x1d000": "ota_data_initial.bin",
        "0x20000": "muse_gadget.bin",
    },
    "app": {"offset": "0x20000", "file": "muse_gadget.bin"},
}


class Verify175cSafetyTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.partitions = Path(__file__).resolve().parents[1] / "partitions_muse.csv"
        self.part_sha = hashlib.sha256(self.partitions.read_bytes()).hexdigest()

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def _run_case(self, sdkconfig_text: str, flasher_args: dict, app_size: int) -> list[str]:
        sdk = self.root / "sdkconfig"
        sdk.write_text(sdkconfig_text, encoding="utf-8")
        fa = self.root / "flasher_args.json"
        fa.write_text(json.dumps(flasher_args), encoding="utf-8")
        app = self.root / "app.bin"
        app.write_bytes(b"\x00" * app_size)
        return verifier.audit_build(sdk, fa, app, self.partitions, expected_partition_sha256=self.part_sha)

    def test_known_good_passes(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertEqual(errors, [])

    def test_forbids_nvs_encryption(self) -> None:
        bad = SAFE_SDKCONFIG.replace("# CONFIG_NVS_ENCRYPTION is not set", "CONFIG_NVS_ENCRYPTION=y")
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("CONFIG_NVS_ENCRYPTION" in e for e in errors), errors)

    def test_forbids_secure_boot_and_flash_encryption(self) -> None:
        bad = SAFE_SDKCONFIG + "\nCONFIG_SECURE_BOOT=y\nCONFIG_SECURE_FLASH_ENC_ENABLED=y\n"
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("CONFIG_SECURE_BOOT" in e for e in errors), errors)
        self.assertTrue(any("CONFIG_SECURE_FLASH_ENC_ENABLED" in e for e in errors), errors)

    def test_rejects_oversized_app_bin(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 4_000_000)
        self.assertTrue(any("app.bin" in e for e in errors), errors)

    def test_rejects_nvs_offset_in_flash_files(self) -> None:
        bad_fa = json.loads(json.dumps(SAFE_FLASHER_ARGS))
        bad_fa["flash_files"]["0x11000"] = "nvs.bin"
        errors = self._run_case(SAFE_SDKCONFIG, bad_fa, 2_500_000)
        self.assertTrue(any("0x11000" in e or "NVS" in e for e in errors), errors)

    def test_rejects_wrong_board(self) -> None:
        bad = SAFE_SDKCONFIG.replace("CONFIG_MUSE_BOARD_WAVESHARE_S3_175C=y", "# CONFIG_MUSE_BOARD_WAVESHARE_S3_175C is not set")
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("WAVESHARE_S3_175C" in e for e in errors), errors)


if __name__ == "__main__":
    unittest.main()
```

- [ ] **Step 4: Run test to verify it fails**

Run in `pwsh`:
```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\esp32"
python -m unittest tests/test_verify_175c_safety.py -v
```
Expected: FAIL with `ModuleNotFoundError: No module named 'verify_175c_safety'`.

- [ ] **Step 5: Implement `verify_175c_safety.py` and `sdkconfig.muse-hk-workshop`**

Create `repo/esp32/tools/verify_175c_safety.py`:
```python
#!/usr/bin/env python3
"""Anti-brick build safety gate for Waveshare ESP32-S3-Touch-AMOLED-1.75C."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path

OTA_SLOT_BYTES = 4 * 1024 * 1024
HEADROOM_BYTES = 256 * 1024
MAX_APP_BYTES = OTA_SLOT_BYTES - HEADROOM_BYTES
NVS_START = 0x11000
NVS_END = 0x11000 + 0xC000

FORBIDDEN_Y_FLAGS = (
    "CONFIG_SECURE_BOOT",
    "CONFIG_SECURE_BOOT_V1_ENABLED",
    "CONFIG_SECURE_BOOT_V2_ENABLED",
    "CONFIG_SECURE_FLASH_ENC_ENABLED",
    "CONFIG_NVS_ENCRYPTION",
    "CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC",
    "CONFIG_EFUSE_VIRTUAL",
)

REQUIRED_EXACT = {
    "CONFIG_IDF_TARGET": '"esp32s3"',
    "CONFIG_MUSE_BOARD_WAVESHARE_S3_175C": "y",
    "CONFIG_ESPTOOLPY_FLASHSIZE": '"32MB"',
    "CONFIG_PARTITION_TABLE_CUSTOM_FILENAME": '"partitions_muse.csv"',
    "CONFIG_MUSE_HK_VOICE": "y",
    "CONFIG_MUSE_CJK_FONT_NOTO_TC": "y",
    "CONFIG_MUSE_WAKEWORD_ENABLE": "y",
}


def parse_sdkconfig(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if "=" in line:
            k, v = line.split("=", 1)
            values[k.strip()] = v.strip()
    return values


def audit_build(
    sdkconfig_path: Path,
    flasher_args_path: Path,
    app_bin_path: Path,
    partitions_path: Path,
    expected_partition_sha256: str | None = None,
) -> list[str]:
    errors: list[str] = []
    cfg = parse_sdkconfig(sdkconfig_path)

    for flag in FORBIDDEN_Y_FLAGS:
        if cfg.get(flag) == "y":
            errors.append(f"FORBIDDEN eFuse/security flag enabled: {flag}=y")

    for key, want in REQUIRED_EXACT.items():
        got = cfg.get(key)
        if got != want:
            errors.append(f"Required config mismatch for {key}: got {got!r}, want {want!r}")

    if not app_bin_path.is_file():
        errors.append(f"Missing app.bin at {app_bin_path}")
    else:
        size = app_bin_path.stat().st_size
        if size <= 0 or size > MAX_APP_BYTES:
            errors.append(
                f"app.bin size {size} bytes exceeds safe limit {MAX_APP_BYTES} bytes (4 MiB - 256 KiB headroom)"
            )

    fa = json.loads(flasher_args_path.read_text(encoding="utf-8"))
    chip = fa.get("extra_esptool_args", {}).get("chip")
    if chip != "esp32s3":
        errors.append(f"flasher_args chip mismatch: got {chip!r}, want 'esp32s3'")

    for off_str, fname in fa.get("flash_files", {}).items():
        off = int(off_str, 0)
        if NVS_START <= off < NVS_END:
            errors.append(f"flash_files writes into NVS range at {off_str} ({fname})")

    if expected_partition_sha256:
        actual = hashlib.sha256(partitions_path.read_bytes()).hexdigest()
        if actual.lower() != expected_partition_sha256.lower():
            errors.append(
                f"partitions_muse.csv SHA-256 changed: got {actual}, want {expected_partition_sha256}"
            )

    return errors


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdkconfig", required=True, type=Path)
    ap.add_argument("--flasher-args", required=True, type=Path)
    ap.add_argument("--app-bin", required=True, type=Path)
    ap.add_argument("--partitions", required=True, type=Path)
    ap.add_argument("--expected-partition-sha256", default=None)
    args = ap.parse_args()

    errors = audit_build(
        args.sdkconfig,
        args.flasher_args,
        args.app_bin,
        args.partitions,
        args.expected_partition_sha256,
    )
    if errors:
        for e in errors:
            print(f"SAFETY FAIL: {e}", file=sys.stderr)
        return 1
    print("SAFETY PASS: 1.75C build passed all anti-brick invariants.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
```

Create `repo/esp32/devices/sdkconfig.muse-hk-workshop`:
```text
# Unified Waveshare 1.75C Hong Kong Cantonese & Bilingual Workshop overlay.
# Load LAST after sdkconfig.muse-waveshare-s3-175c, wifi-portal, wakeword, cjk-noto-tc.

# Workshop features
CONFIG_MUSE_HK_VOICE=y
CONFIG_MUSE_UI_LANG_BILINGUAL_HK=y
CONFIG_MUSE_TAP_TO_INTERRUPT=y

# Keep secondary HTTPS/TLS buffers (Gemini STT / Fish / Azure / Relay TTS) in 8 MB PSRAM
# so Internal DMA RAM stays well above Home Link's 16 KB minimum.
CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y

# Explicit anti-brick safety locks (never burn eFuses)
# CONFIG_SECURE_BOOT is not set
# CONFIG_SECURE_FLASH_ENC_ENABLED is not set
# CONFIG_NVS_ENCRYPTION is not set
# CONFIG_GADGET_SDK_TOKEN_WARN is not set
```

- [ ] **Step 6: Run safety tests and commit**

Run in `pwsh`:
```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\esp32"
python -m unittest tests/test_verify_175c_safety.py -v
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add docs/superpowers esp32/devices/sdkconfig.muse-hk-workshop esp32/tools/verify_175c_safety.py esp32/tests/test_verify_175c_safety.py
$msg = @'
chore: add Phase 1 spec, 1.75C workshop overlay, and anti-brick safety gate

- Add Phase 1 design spec and implementation plan
- Add sdkconfig.muse-hk-workshop with PSRAM TLS and anti-eFuse locks
- Add verify_175c_safety.py with known-bad and known-good unit tests
'@
git commit -m $msg
```
Expected: 6/6 tests PASS and clean commit on `main`.

---

### Task 2: `muse_hk_voice` Component — NVS Config Store, Presets & Wired USB Console

**Files:**
- Create: `repo/esp32/components/muse_hk_voice/CMakeLists.txt`
- Create: `repo/esp32/components/muse_hk_voice/Kconfig`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_voice_presets.h`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_voice_config.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_voice_config.c`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_console.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_console.c`
- Test: `repo/esp32/tests/test_hk_voice_config.py` (compiles and runs a pure-C/host test harness in CI or via Python/ctypes/compiler check, plus validates URL/masking rules)

**Interfaces:**
- Produces:
  - `typedef enum { HK_STT_MUSE = 0, HK_STT_GEMINI = 1 } hk_stt_mode_t;`
  - `typedef enum { HK_TTS_OFF = 0, HK_TTS_FISH = 1, HK_TTS_AZURE = 2, HK_TTS_RELAY = 3 } hk_tts_mode_t;`
  - `typedef struct { bool ui_zh_hk; hk_stt_mode_t stt_mode; char stt_key[129]; char stt_model[49]; hk_tts_mode_t tts_mode; char tts_key[129]; char tts_model[49]; char tts_voice[97]; char tts_region[25]; char tts_url[193]; bool cantonese_hint; } hk_voice_cfg_t;`
  - `esp_err_t hk_voice_config_init(void);`
  - `void hk_voice_config_get(hk_voice_cfg_t *out);`
  - `esp_err_t hk_voice_config_set_ui_zh_hk(bool zh_hk);`
  - `esp_err_t hk_voice_config_set_stt_mode(hk_stt_mode_t mode);`
  - `esp_err_t hk_voice_config_set_stt_key(const char *key);`
  - `esp_err_t hk_voice_config_set_stt_model(const char *model);`
  - `esp_err_t hk_voice_config_set_tts_mode(hk_tts_mode_t mode);`
  - `esp_err_t hk_voice_config_set_tts_key(const char *key);`
  - `esp_err_t hk_voice_config_set_tts_model(const char *model);`
  - `esp_err_t hk_voice_config_set_tts_voice(const char *voice);`
  - `esp_err_t hk_voice_config_set_tts_region(const char *region);`
  - `esp_err_t hk_voice_config_set_tts_url(const char *url);`
  - `esp_err_t hk_voice_config_set_hint(bool on);`
  - `bool hk_voice_url_allowed(const char *url);`
  - `bool hk_console_command(const char *cmd, const char *val, const char **res_out);` (writes `@voice {...}` JSON on `voice.status`, never includes raw API keys!)
  - `void hk_console_format_status(const hk_voice_cfg_t *cfg, char *buf, size_t cap);`

- [ ] **Step 1: Verify Fish Audio Cantonese voice reference IDs before authoring `hk_voice_presets.h`**

Check Fish Audio's current public Cantonese voices (or confirm user's preferred default reference ID) and keep `HK_FISH_DEFAULT_VOICE_ID` overridable via NVS `voice.tts_voice=...` (empty string fallback uses Fish Audio's default Cantonese model or prompts user in Web Flasher).

- [ ] **Step 2: Create `Kconfig`, `CMakeLists.txt`, `hk_voice_presets.h`, `hk_voice_config.h`, `hk_console.h`**

Create `repo/esp32/components/muse_hk_voice/Kconfig`:
```kconfig
menu "Muse HK Voice & Bilingual Workshop"
    config MUSE_HK_VOICE
        bool "Enable HK Cantonese STT/TTS router and USB provisioning console"
        depends on MUSE_ENABLED
        default n
        help
            Adds NVS-configurable Cantonese Gemini STT and Fish Audio / Azure /
            OpenAI-compatible Relay TTS providers plus wired-USB provisioning commands.
endmenu
```

Create `repo/esp32/components/muse_hk_voice/CMakeLists.txt`:
```cmake
set(srcs)
if(CONFIG_MUSE_HK_VOICE)
    list(APPEND srcs
        "hk_voice_config.c"
        "hk_console.c"
        "hk_tts_format.c"
        "hk_tts_router.c"
        "hk_stt_format.c"
        "hk_stt_gemini.c"
        "hk_voice.c"
    )
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES muse nvs_flash esp_http_client esp-tls json mbedtls freertos
)
```

Create `repo/esp32/components/muse_hk_voice/include/hk_voice_presets.h`:
```c
#pragma once

#define HK_STT_DEFAULT_MODEL        "gemini-2.5-flash-lite"
#define HK_FISH_DEFAULT_MODEL       "s3-pro"
#define HK_AZURE_DEFAULT_REGION     "eastasia"
#define HK_AZURE_VOICE_FEMALE       "zh-HK-HiuMaanNeural"
#define HK_AZURE_VOICE_MALE         "zh-HK-WanLungNeural"
#define HK_AZURE_VOICE_FEMALE_2     "zh-HK-HiuGaaiNeural"
#define HK_RELAY_DEFAULT_MODEL      "tts-1"
#define HK_TEST_PHRASE_ZH_HK        "你好，我係你嘅廣東話 Muse 助理！"
#define HK_TEST_PHRASE_EN           "Hello, your Cantonese Muse assistant is ready."
```

Create `repo/esp32/components/muse_hk_voice/include/hk_voice_config.h`:
```c
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_KEY_MAX     128
#define HK_MODEL_MAX    48
#define HK_VOICE_MAX    96
#define HK_REGION_MAX   24
#define HK_URL_MAX     192

typedef enum {
    HK_STT_MUSE = 0,
    HK_STT_GEMINI = 1,
} hk_stt_mode_t;

typedef enum {
    HK_TTS_OFF = 0,
    HK_TTS_FISH = 1,
    HK_TTS_AZURE = 2,
    HK_TTS_RELAY = 3,
} hk_tts_mode_t;

typedef struct {
    bool ui_zh_hk;
    hk_stt_mode_t stt_mode;
    char stt_key[HK_KEY_MAX + 1];
    char stt_model[HK_MODEL_MAX + 1];
    hk_tts_mode_t tts_mode;
    char tts_key[HK_KEY_MAX + 1];
    char tts_model[HK_MODEL_MAX + 1];
    char tts_voice[HK_VOICE_MAX + 1];
    char tts_region[HK_REGION_MAX + 1];
    char tts_url[HK_URL_MAX + 1];
    bool cantonese_hint;
} hk_voice_cfg_t;

void hk_voice_config_defaults(hk_voice_cfg_t *out);
bool hk_voice_url_allowed(const char *url);
bool hk_voice_token_safe(const char *s, size_t max_len);

esp_err_t hk_voice_config_init(void);
void hk_voice_config_get(hk_voice_cfg_t *out);

esp_err_t hk_voice_config_set_ui_zh_hk(bool zh_hk);
esp_err_t hk_voice_config_set_stt_mode(hk_stt_mode_t mode);
esp_err_t hk_voice_config_set_stt_key(const char *key);
esp_err_t hk_voice_config_set_stt_model(const char *model);
esp_err_t hk_voice_config_set_tts_mode(hk_tts_mode_t mode);
esp_err_t hk_voice_config_set_tts_key(const char *key);
esp_err_t hk_voice_config_set_tts_model(const char *model);
esp_err_t hk_voice_config_set_tts_voice(const char *voice);
esp_err_t hk_voice_config_set_tts_region(const char *region);
esp_err_t hk_voice_config_set_tts_url(const char *url);
esp_err_t hk_voice_config_set_hint(bool on);

#ifdef __cplusplus
}
#endif
```

Create `repo/esp32/components/muse_hk_voice/include/hk_console.h`:
```c
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "hk_voice_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Formats "@voice {...}\n" without ever including stt_key or tts_key values. */
void hk_console_format_status(const hk_voice_cfg_t *cfg, char *buf, size_t cap);

/* Wired-USB-only command handler called from muse_ble.c run_command().
 * Returns true if `cmd` was handled (sets *res_out to "ok" or "error: ..."). */
bool hk_console_command(const char *cmd, const char *val, const char **res_out);

#ifdef __cplusplus
}
#endif
```

- [ ] **Step 3: Implement `hk_voice_config.c` and `hk_console.c`**

Create `repo/esp32/components/muse_hk_voice/hk_voice_config.c` implementing:
- `hk_voice_config_defaults()` (default `ui_zh_hk = true`, `stt_mode = HK_STT_GEMINI`, `stt_model = HK_STT_DEFAULT_MODEL`, `tts_mode = HK_TTS_FISH`, `tts_model = HK_FISH_DEFAULT_MODEL`, `tts_region = HK_AZURE_DEFAULT_REGION`, `cantonese_hint = true`, empty keys/url).
- `hk_voice_url_allowed(url)`: rejects CR/LF/whitespace, allows empty string (clears URL), `https://...`, or private LAN `http://192.168.`, `http://10.`, `http://172.16.`..`172.31.`, `http://127.0.0.1`. Rejects public cleartext `http://`.
- `hk_voice_token_safe(s, max_len)`: verifies length `<= max_len` and forbids control characters (`< 0x20` or `0x7F`, preventing HTTP header CRLF injection).
- Mutex-protected RAM cache synced to NVS namespace `"hk_voice"` on every setter (`nvs_open("hk_voice", NVS_READWRITE, &h)` -> write -> `nvs_commit` -> `nvs_close`).
- When `hk_voice_config_set_ui_zh_hk()` succeeds, also calls `muse_lang_set_zh_hk(zh_hk)` when built on device (`#ifndef HK_HOST_TEST`).

Create `repo/esp32/components/muse_hk_voice/hk_console.c` implementing:
- `hk_console_format_status()` emitting `@voice {"ui_lang":"zh_hk","stt":"gemini","stt_key_set":true,"stt_model":"...","tts":"fish","tts_key_set":true,"tts_model":"...","tts_voice":"...","tts_region":"...","tts_url":"...","hint":true}\n` via `cJSON` (zero raw keys!).
- `hk_console_command()` parsing:
  - `ui_lang` (`zh_hk` | `en`)
  - `voice.status` (prints `@voice {...}` over `muse_console_write`)
  - `voice.stt` (`gemini` | `muse`)
  - `voice.stt_key` (stores/clears key)
  - `voice.stt_model` (non-empty safe token)
  - `voice.tts` (`fish` | `azure` | `relay` | `off`)
  - `voice.tts_key` (stores/clears key)
  - `voice.tts_model` (safe token)
  - `voice.tts_voice` (safe token)
  - `voice.tts_region` (safe token)
  - `voice.tts_url` (validated by `hk_voice_url_allowed`)
  - `voice.hint` (`0` | `1`)
  - `voice.test` (triggers `hk_tts_test_speak()`)

- [ ] **Step 4: Write failing host test `repo/esp32/tests/test_hk_voice_config.py` and run in CI / host**

Create `repo/esp32/tests/test_hk_voice_config.py` that compiles `hk_voice_config.c` and `hk_console.c` with `-DHK_HOST_TEST` against minimal fake NVS/console headers (following upstream `esp32/tests/test_muse_*.py` pattern) and asserts:
- Defaults load cleanly when NVS is empty.
- `hk_voice_url_allowed` accepts `https://relay.example.com/tts`, `http://192.168.1.50:8080/tts`, `""`, and rejects `http://evil.com/tts`, `https://a\r\nb`.
- `hk_voice_token_safe` rejects CR/LF header injection (`"sk_test\r\nX-Evil: 1"`).
- `hk_console_format_status` reports `stt_key_set: true` / `tts_key_set: true` and **NEVER** contains the secret substring anywhere in the JSON output.
- Setting `voice.tts=invalid` returns `"error: bad value"` without corrupting stored config.

Run (when a C compiler is available on Linux CI, or validate syntax/static checks locally on Windows):
```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\esp32"
python -m unittest tests/test_hk_voice_config.py -v
```
Expected: PASS (all assertions green in Linux CI; on Windows without gcc, skips cleanly only if no host cc is installed while static/Python checks still run — CI job requires gcc and fails on skip).

- [ ] **Step 5: Commit Task 2**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add esp32/components/muse_hk_voice esp32/tests/test_hk_voice_config.py
git commit -m "feat(hk-voice): add NVS voice config, presets, and wired-USB console"
```

---

### Task 3: `muse_hk_voice` — Multi-Provider Cantonese TTS Router (`muse_tts.h`)

**Files:**
- Create: `repo/esp32/components/muse_hk_voice/include/hk_tts_format.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_tts_format.c`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_tts_router.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_tts_router.c`
- Test: `repo/esp32/tests/test_hk_tts_router.py`

**Interfaces:**
- Consumes: `hk_voice_config_get()` (Task 2), `muse_tts_provider_t` (`esp32/components/muse/muse_tts.h`).
- Produces:
  - `size_t hk_tts_sanitize_text(const char *in, char *out, size_t cap);` (strips Markdown `**`/`#`/`` ` ``/URLs, trims whitespace, caps cleanly on UTF-8 character boundary at `<= 400` bytes).
  - `char *hk_tts_build_fish_body(const char *text, const char *voice_id);` (JSON `{"text":..., "reference_id":..., "format":"mp3", "mp3_bitrate":64}` — omits `reference_id` if empty).
  - `size_t hk_tts_build_azure_ssml(const char *text, const char *voice_name, char *out, size_t cap);` (XML-escapes `& < > " '` into `<speak version='1.0' xml:lang='zh-HK'><voice name='...'>...</voice></speak>`).
  - `char *hk_tts_build_relay_body(const char *text, const char *model, const char *voice);` (OpenAI-compatible `{"model":..., "voice":..., "input":..., "response_format":"mp3"}`).
  - `const muse_tts_provider_t *hk_tts_get_provider(void);`
  - `bool hk_tts_test_speak(void);` (speaks `HK_TEST_PHRASE_ZH_HK` / `HK_TEST_PHRASE_EN` through the speaker pipeline when idle).

- [ ] **Step 1: Write pure-C formatter & ring-buffer header + failing host test (`test_hk_tts_router.py`)**

Create `repo/esp32/components/muse_hk_voice/include/hk_tts_format.h`:
```c
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HK_TTS_MAX_TEXT_BYTES 400

size_t hk_tts_sanitize_text(const char *in, char *out, size_t cap);
char *hk_tts_build_fish_body(const char *text, const char *voice_id);
size_t hk_tts_build_azure_ssml(const char *text, const char *voice_name, char *out, size_t cap);
char *hk_tts_build_relay_body(const char *text, const char *model, const char *voice);

typedef struct {
    uint8_t *buf;
    size_t cap;
    volatile size_t head;
    volatile size_t tail;
} hk_ring_t;

void hk_ring_init(hk_ring_t *r, uint8_t *storage, size_t cap);
void hk_ring_reset(hk_ring_t *r);
size_t hk_ring_write(hk_ring_t *r, const uint8_t *data, size_t len);
size_t hk_ring_read(hk_ring_t *r, uint8_t *out, size_t len);
size_t hk_ring_avail(const hk_ring_t *r);

#ifdef __cplusplus
}
#endif
```

Write `repo/esp32/tests/test_hk_tts_router.py` testing:
1. `hk_tts_sanitize_text("**今日天氣**：25°C，見 https://hko.gov.hk/a")` strips `**` and URL, preserves valid UTF-8 Cantonese text.
2. Long 600-byte Traditional Chinese string truncates cleanly without splitting a 3-byte UTF-8 sequence.
3. `hk_tts_build_fish_body` includes `"format":"mp3"`, `"mp3_bitrate":64`, and omits `"reference_id"` when voice is empty.
4. `hk_tts_build_azure_ssml` escapes `<script>&"'` properly inside `<voice name='zh-HK-HiuMaanNeural'>`.
5. `hk_tts_build_relay_body` generates valid OpenAI-compatible JSON with `"response_format":"mp3"`.
6. `hk_ring_write`/`hk_ring_read` handles wrap-around and `hk_ring_reset` drops stale bytes.

- [ ] **Step 2: Implement `hk_tts_format.c` and `hk_tts_router.c`**

Key invariants in `hk_tts_router.c`:
- Allocates `65536` bytes (`64 KB`) ring buffer once in `MALLOC_CAP_SPIRAM`.
- Uses monotonic `atomic_uint s_req_gen`; `start(text)` copies sanitized text into a PSRAM slot, increments `s_req_gen`, resets the ring buffer, sets state `MUSE_TTS_RUNNING`, and notifies the PSRAM-stacked worker task (`xTaskCreateWithCaps(..., 8192, ..., MALLOC_CAP_SPIRAM)`).
- If `cfg.tts_mode == HK_TTS_OFF`, or `(fish|azure)` with empty `tts_key`, or `relay` with empty `tts_url`, or sanitized text is empty -> `start()` immediately returns `false` (graceful silent captions fallback!).
- `cancel()` bumps `s_req_gen`, resets ring buffer, sets `MUSE_TTS_IDLE`; the HTTP event callback checks `req_gen != s_req_gen` on every chunk and returns `ESP_FAIL` to abort the HTTP request immediately without writing stale bytes!
- HTTP endpoints:
  - Fish Audio: `POST https://api.fish.audio/v1/tts`, headers `Authorization: Bearer <key>`, `Content-Type: application/json`, `model: <tts_model or s3-pro>`.
  - Azure Speech: `POST https://<region>.tts.speech.microsoft.com/cognitiveservices/v1`, headers `Ocp-Apim-Subscription-Key: <key>`, `Content-Type: application/ssml+xml`, `X-Microsoft-OutputFormat: audio-24khz-48kbitrate-mono-mp3`, `User-Agent: MuseGadgetHK`.
  - Relay / OpenAI-compat: `POST <tts_url>`, header `Content-Type: application/json`, optional `Authorization: Bearer <key>` if `tts_key[0]`.
- Timeout: `15000 ms`, `crt_bundle_attach = esp_crt_bundle_attach`, `disable_auto_redirect = true`.
- `esp_http_client_cleanup()` always executes on every exit path so TLS memory is freed immediately.

- [ ] **Step 3: Run TTS formatter/ring tests and commit**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\esp32"
python -m unittest tests/test_hk_tts_router.py -v
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add esp32/components/muse_hk_voice/include/hk_tts_format.h esp32/components/muse_hk_voice/hk_tts_format.c esp32/components/muse_hk_voice/include/hk_tts_router.h esp32/components/muse_hk_voice/hk_tts_router.c esp32/tests/test_hk_tts_router.py
git commit -m "feat(hk-voice): add multi-provider Cantonese TTS router (Fish/Azure/Relay)"
```

---

### Task 4: `muse_hk_voice` — Gemini Cantonese STT Provider (`muse_stt.h`)

**Files:**
- Create: `repo/esp32/components/muse/muse_stt.h`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_stt_format.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_stt_format.c`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_stt_gemini.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_stt_gemini.c`
- Create: `repo/esp32/components/muse_hk_voice/include/hk_voice.h`
- Create: `repo/esp32/components/muse_hk_voice/hk_voice.c`
- Test: `repo/esp32/tests/test_hk_stt_gemini.py`

**Interfaces:**
- Consumes: `hk_voice_config_get()` (Task 2), `hk_tts_get_provider()` (Task 3).
- Produces:
  - `muse_stt.h`:
    ```c
    typedef enum {
        MUSE_STT_IDLE,
        MUSE_STT_RECORDING,
        MUSE_STT_RUNNING,
        MUSE_STT_DONE,
        MUSE_STT_FAILED,
    } muse_stt_state_t;

    typedef struct {
        bool (*enabled)(void);
        bool (*begin)(void);
        void (*audio)(const int16_t *pcm, size_t frames);
        bool (*finish)(void);
        muse_stt_state_t (*state)(void);
        size_t (*take_text)(char *out, size_t cap);
        void (*cancel)(void);
    } muse_stt_provider_t;

    void muse_stt_set_provider(const muse_stt_provider_t *provider);
    ```
  - `void hk_voice_init(void);` (initializes NVS config, applies `ui_lang`, registers both `muse_tts_set_provider` and `muse_stt_set_provider`).

- [ ] **Step 1: Create `muse_stt.h`, `hk_stt_format.h`, and failing host test `test_hk_stt_gemini.py`**

Create `repo/esp32/components/muse/muse_stt.h` with the exact interface above.
Create `repo/esp32/components/muse_hk_voice/include/hk_stt_format.h`:
```c
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HK_STT_SAMPLE_RATE      16000
#define HK_STT_MAX_SECONDS      15
#define HK_STT_MAX_PCM_BYTES    (HK_STT_SAMPLE_RATE * 2 * HK_STT_MAX_SECONDS)
#define HK_STT_WAV_HEADER_BYTES 44

void hk_stt_write_wav_header(uint8_t hdr[HK_STT_WAV_HEADER_BYTES], uint32_t pcm_bytes, uint32_t sample_rate);
/* Extracts candidates[0].content.parts[0].text, trims surrounding whitespace/newlines. */
bool hk_stt_parse_gemini_response(const char *json, char *out, size_t cap);
/* Builds Gemini generateContent URL: https://generativelanguage.googleapis.com/v1beta/models/<model>:generateContent */
bool hk_stt_build_gemini_url(const char *model, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
```

Write `repo/esp32/tests/test_hk_stt_gemini.py` testing:
1. `hk_stt_write_wav_header` writes exact RIFF/WAVE/fmt /data header for 16 kHz 16-bit mono PCM (chunk sizes `pcm_bytes + 36` and `pcm_bytes`).
2. `hk_stt_parse_gemini_response` extracts `"聽日香港天氣點呀？"` from realistic Gemini JSON, trims trailing `\n`, and returns `false` on empty text, blocked candidates, or malformed JSON.
3. `hk_stt_build_gemini_url` rejects models containing `/` or `?` or whitespace (URL injection prevention) and formats valid `gemini-2.5-flash-lite` URL cleanly.

- [ ] **Step 2: Implement `hk_stt_format.c`, `hk_stt_gemini.c`, and `hk_voice.c`**

Key invariants in `hk_stt_gemini.c`:
- Allocates `HK_STT_WAV_HEADER_BYTES + HK_STT_MAX_PCM_BYTES` (~480 KB) once in `MALLOC_CAP_SPIRAM` when `begin()` runs (or lazily once on first use and reused, never allocated on internal RAM).
- `enabled()` returns `cfg.stt_mode == HK_STT_GEMINI && cfg.stt_key[0] != '\0'`.
- `audio(pcm, frames)` appends up to `HK_STT_MAX_PCM_BYTES` without overflow.
- `finish()` writes the 44-byte WAV header at offset 0 and wakes the PSRAM worker task (`xTaskCreateWithCaps(..., 10240, ..., MALLOC_CAP_SPIRAM)`).
- Worker Base64-encodes the WAV in chunks directly into a PSRAM JSON request body (`{"contents":[{"parts":[{"text":"請將呢段語音精準轉錄為香港繁體中文（廣東話口語可保留自然粵語用字，中英夾雜保留英文詞彙）。只輸出轉錄文字，唔好加任何解釋或標點以外嘅前綴。"},{"inline_data":{"mime_type":"audio/wav","data":"<base64>"}}]}]}`), POSTs with header `x-goog-api-key: <stt_key>` (never puts the API key in the URL query string so it can't leak into logs!), reads response into a 16 KB PSRAM buffer, parses text via `hk_stt_parse_gemini_response`, and frees the JSON body + HTTP client immediately.
- If `cfg.cantonese_hint` is enabled and transcript is non-empty, passes pure transcript cleanly (Muse's persona / Cantonese wording already cues Cantonese reply; if `cantonese_hint` is on and text is purely English or ambiguous, optionally append concise instruction only when configured — keeping `MUSE_CHAT_EV_HEARD` clean!).
- `cancel()` bumps generation atomic so any in-flight HTTP call aborts cleanly and never publishes stale text.

Create `repo/esp32/components/muse_hk_voice/include/hk_voice.h` and `hk_voice.c`:
```c
#include "hk_voice.h"
#include "hk_console.h"
#include "hk_voice_config.h"
#include "hk_tts_router.h"
#include "hk_stt_gemini.h"
#include "muse_ble.h"
#include "muse_lang.h"
#include "muse_settings_ui.h"
#include "muse_stt.h"
#include "muse_tts.h"

void hk_voice_init(void)
{
    if (hk_voice_config_init() == ESP_OK) {
        hk_voice_cfg_t cfg;
        hk_voice_config_get(&cfg);
        muse_lang_set_zh_hk(cfg.ui_zh_hk);
    }
    muse_tts_set_provider(hk_tts_get_provider());
    muse_stt_set_provider(hk_stt_get_provider());
    muse_ble_set_wired_cmd_hook(hk_console_command);
    muse_settings_set_voice_ui_ops(hk_voice_ui_ops());
}
```

- [ ] **Step 3: Run STT formatter tests and commit**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\esp32"
python -m unittest tests/test_hk_stt_gemini.py -v
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add esp32/components/muse/muse_stt.h esp32/components/muse_hk_voice esp32/tests/test_hk_stt_gemini.py
git commit -m "feat(hk-voice): add Gemini Cantonese STT provider and hk_voice_init"
```

---

### Task 5: Minimal Upstream Firmware Hooks (5 Files)

**Files:**
- Modify: `repo/esp32/components/muse/CMakeLists.txt` (add optional dependency/priv_requires or link order if needed; keep `muse_hk_voice` calling `muse`, and `muse_app.c`/`muse_ble.c`/`muse_settings_ui.c` calling weak hooks or `PRIV_REQUIRES muse_hk_voice` under `CONFIG_MUSE_HK_VOICE` — note: to avoid circular CMake `REQUIRES` between `muse` and `muse_hk_voice`, `muse` defines clean weak hooks or header callbacks registered by `muse_hk_voice` from `esp32/main/app.c`! **CRITICAL ARCHITECTURE IMPROVEMENT**: Calling `hk_voice_init()` from `esp32/main/app.c` right before `muse_app_run()` completely avoids ANY circular dependency between `muse` and `muse_hk_voice`! Let's use a 1-function callback registration `muse_ble_set_ext_console_handler()` and `muse_settings_ui` callbacks via a tiny `muse_hk_bridge.h` in `muse`, OR register console/UI hooks at startup from `main/app.c`!)

Let's lock in that **zero-circular-dependency** design explicitly:
- `muse_hk_voice` `REQUIRES muse` (one-way DAG: `main` -> `muse_hk_voice` -> `muse`!).
- `muse` does **NOT** depend on `muse_hk_voice`! Instead, `muse` exposes 3 tiny optional registration hooks (guarded by `#if CONFIG_MUSE_HK_VOICE` or unconditional lightweight pointers):
  1. `muse_tts_set_provider()` — **already exists in upstream `muse_tts.h`**!
  2. `muse_stt_set_provider()` — added in `muse_stt.h` + `muse_chat_session.cpp` (~35 lines).
  3. `muse_ble_set_wired_cmd_hook(bool (*fn)(const char *cmd, const char *val, const char **res_out))` in `muse_ble.h`/`muse_ble.c` (+ mask `voice.stt_key`/`voice.tts_key` in `report()`).
  4. `muse_settings_set_voice_ui_ops(const muse_voice_ui_ops_t *ops)` in `muse_settings_ui.h`/`muse_settings_ui.c` so the "Language & Voice" settings page reads/cycles language, TTS mode, STT mode, and triggers Test Voice without `muse` including any `muse_hk_voice` headers!
- `esp32/main/main.c` (or `muse_glue.c`) calls `hk_voice_init()` once before `muse_app_run()`.

**Interfaces:**
- Consumes: `muse_tts_set_provider`, `muse_stt_set_provider`, `hk_voice_init`, `hk_console_command`.
- Produces: Zero circular CMake dependencies; upstream `muse` builds identically with `CONFIG_MUSE_HK_VOICE=n`.

- [ ] **Step 1: Hook `muse_stt.h` into `esp32/components/muse/muse_chat_session.cpp`**

Add:
- `#include "muse_stt.h"`
- `static std::atomic<const muse_stt_provider_t *> s_stt{nullptr};`
- `extern "C" void muse_stt_set_provider(const muse_stt_provider_t *provider)` (validates all 7 function pointers non-NULL).
- `bool ext_stt;` in `s_turn`.
- In `turn_begin(gen)`: before `if (VOICE_NOTE)`, if `const auto *stt = s_stt.load(); stt && stt->enabled() && stt->begin()`, set `s_turn.ext_stt = true; s_turn.phase = P_LISTEN; return;`.
- Helper `record_ext_stt()`: drains 16 kHz PCM from `s_in` into `stt->audio(buf, frames)` respecting `note_goes_on()` and `NOTE_MAX_BYTES`; on `s_turn.end_requested`, checks `secs < 0.3` -> `turn_fail("DIDN'T CATCH THAT")`, else calls `stt->finish()` and transitions `s_turn.phase = P_WAIT_FINAL`.
- In `listen_pump()` / `P_LISTEN`: if `s_turn.ext_stt`, run `record_ext_stt()`.
- In session loop when `s_turn.phase == P_WAIT_FINAL && s_turn.ext_stt`: poll `stt->state()`; on `MUSE_STT_DONE`, read transcript via `stt->take_text(text, sizeof(text))` and call existing `post_chat(text)`; on `MUSE_STT_FAILED`/`MUSE_STT_IDLE`, call `turn_fail("DIDN'T CATCH THAT")`.
- In `turn_reset()` / `turn_fail()` / cancel path: if `s_turn.ext_stt`, call `stt->cancel()` and clear `s_turn.ext_stt = false`.

- [ ] **Step 2: Hook wired-USB console & secret masking in `esp32/components/muse/muse_ble.h` & `muse_ble.c`**

In `muse_ble.c`:
- Add `secret` check for `!strcmp(cmd, "voice.stt_key") || !strcmp(cmd, "voice.tts_key")` inside `report()`.
- In `run_command()`:
  ```c
  } else if (!wireless && s_wired_cmd_hook && s_wired_cmd_hook(cmd, v, &res)) {
      /* wired USB extension commands (e.g. ui_lang, voice.*) */
  } else if (wireless && (!strcmp(cmd, "ui_lang") || !strncmp(cmd, "voice.", 6))) {
      res = "error: wired USB only";
  ```

- [ ] **Step 3: Add "Language & Voice" settings page in `esp32/components/muse/muse_settings_ui.c`**

Register `muse_voice_ui_ops_t` (callbacks for getting/toggling UI language, cycling TTS mode + returning display label, cycling STT mode + returning display label, and triggering Test Voice). When registered, `build_home()` adds the `"Language & Voice"` row right after `"Sound"`, and `build_voice_page()` renders 4 crisp touch rows using existing `muse_settings_ui.c` row helpers (`T(...)` localized!).

- [ ] **Step 4: Register `hk_voice_init()` from `esp32/main/muse_glue.c` (or `main.c`) and update `esp32/main/CMakeLists.txt`**

Add `muse_hk_voice` to `esp32/main/CMakeLists.txt` `REQUIRES`, and call `#if CONFIG_MUSE_HK_VOICE hk_voice_init(); #endif` right after `muse_settings_init()` / before `muse_chat_start()` (or inside `muse_glue.c` right before `muse_app_run()`).

- [ ] **Step 5: Verify upstream host tests still pass and commit**

Run existing `test_muse_chat_session.py` (in CI / host) and commit:
```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add esp32/components/muse esp32/main esp32/components/muse_hk_voice
git commit -m "feat(muse): wire zero-cycle STT, wired-USB console, and Language/Voice settings hooks"
```

---

### Task 6: Hong Kong Traditional Chinese Bilingual UI & `GameLocalization_Framework (LocAI)` Pipeline

**Files:**
- Create: `repo/esp32/tools/hk_l10n/hk_gadget_ui.yaml`
- Create: `repo/esp32/tools/hk_l10n/extract_strings.py`
- Create: `repo/esp32/tools/hk_l10n/build_lang_inc.py`
- Create: `repo/esp32/tools/hk_l10n/verify_zh_hk_glyphs.py`
- Create: `repo/esp32/tools/hk_l10n/strings_zh_hk.json`
- Create: `repo/esp32/components/muse/muse_lang_zh_hk.inc`
- Modify: `repo/esp32/components/muse/Kconfig` (add `CONFIG_MUSE_UI_LANG_BILINGUAL_HK`)
- Modify: `repo/esp32/components/muse/muse_lang.h` & `repo/esp32/components/muse/muse_lang.c`
- Test: `repo/esp32/tests/test_muse_lang_hk.py`

**Interfaces:**
- Consumes: `V:\MCP\Cursor\GameLocalization_Framework` (`locai`), `esp32/components/muse/fonts/muse_font_cjk_noto_tc_16.c`.
- Produces:
  - `void muse_lang_set_zh_hk(bool on);`
  - `bool muse_lang_is_zh_hk(void);`
  - Verified `muse_lang_zh_hk.inc` with 100% glyph coverage in `muse_font_cjk_noto_tc_16.c` and 100% `printf` conversion parity.

- [ ] **Step 1: Create `hk_gadget_ui.yaml` style guide and `extract_strings.py`**

Create `repo/esp32/tools/hk_l10n/hk_gadget_ui.yaml` defining Hong Kong Traditional Chinese terminology (e.g., `Wake word -> 喚醒詞`, `Microphone -> 咪高峰`, `Pairing code -> 配對碼`, `Battery -> 電量`, `Voice notes -> 語音訊息`, `Speaker -> 喇叭`, `Brightness -> 亮度`, `Auto-sleep -> 自動休眠`, `Language & Voice -> 語言與語音`), concise length limits for the 466×466 circular screen, and forbidden Mainland terms.

Write `extract_strings.py` to pull the full `STATUS`, `MESSAGES`, and `MENU` English keys from upstream `muse_lang.c` (`PT_BR` full table + our new `"Language & Voice"` / `"UI Language"` / `"Voice TTS"` / `"Speech STT"` / `"Test Voice"` strings) into `strings_en.json`.

- [ ] **Step 2: Run `LocAI` (`V:\MCP\Cursor\GameLocalization_Framework`) + review & lock `strings_zh_hk.json`**

Use `LocAI` with `hk_gadget_ui.yaml` + glossary to generate/critic-check `strings_zh_hk.json`, then verify every entry manually for natural Hong Kong Cantonese/Traditional Chinese UI tone.

- [ ] **Step 3: Write failing glyph & placeholder verifier `verify_zh_hk_glyphs.py` + `test_muse_lang_hk.py`**

`verify_zh_hk_glyphs.py` parses actual Unicode codepoints from `esp32/components/muse/fonts/muse_font_cjk_noto_tc_16.c` (matching LVGL font range tables `range_start`/`range_length`/`unicode_list` OR comments — inspect the exact format of `muse_font_cjk_noto_tc_16.c` first and test the verifier on a known-missing glyph like `U+20000` to prove the check catches missing glyphs!).
Also verifies:
- Every English key exists in `esp32/components/muse/*.c*`.
- Every `printf` conversion sequence (`%d`, `%.1f`, `%s`, `%%`) matches English verbatim.
- Zero duplicate English keys.

- [ ] **Step 4: Generate `muse_lang_zh_hk.inc` and update `muse_lang.h` / `muse_lang.c` / `muse/Kconfig`**

In `muse_lang.c`:
- Under `#if CONFIG_MUSE_UI_LANG_BILINGUAL_HK`:
  - `static atomic_bool s_zh_hk = true;`
  - `muse_lang_set_zh_hk(bool on)` / `muse_lang_is_zh_hk(void)`
  - `muse_lang_status/message/menu(en)` returns `en` immediately if `!s_zh_hk`, else looks up in `muse_lang_zh_hk.inc`.
  - `muse_lang_montserrat(const lv_font_t *font)` attaches `.fallback = &muse_font_cjk_noto_tc_16` to static copies of `lv_font_montserrat_14`, `_16`, `_20`, `_28` so all menus and status headers render Traditional Chinese seamlessly alongside English/digits!

- [ ] **Step 5: Run `test_muse_lang_hk.py` (including known-missing-glyph test) and commit**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\esp32"
python -m unittest tests/test_muse_lang_hk.py -v
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add esp32/tools/hk_l10n esp32/components/muse/Kconfig esp32/components/muse/muse_lang.h esp32/components/muse/muse_lang.c esp32/components/muse/muse_lang_zh_hk.inc esp32/tests/test_muse_lang_hk.py
git commit -m "feat(l10n): add runtime HK Traditional Chinese UI with Noto Sans TC glyph verification"
```

---

### Task 7: Personal Waveshare 1.75C Web Flasher (4-Step Bilingual Workshop UX + Voice Provisioning)

**Files:**
- Modify: `repo/web-flasher/boards.json` (only `muse-waveshare-s3-175c`)
- Modify: `repo/web-flasher/flasher-core.js` (extend `SECRET_KEY_PATTERN` to include `stt_key|tts_key`)
- Create: `repo/web-flasher/voice-config.js`
- Modify: `repo/web-flasher/i18n.js` (add `zh-HK` default + `en`, preserve every key)
- Modify: `repo/web-flasher/index.html` (4-step Workshop UI, keep CSP `script-src 'self'`, `connect-src 'self'`, vendored ESP Web Tools 10.4.0 intact!)
- Modify: `repo/web-flasher/page.js` (integrate `voice-config.js`, post-flash default `>ui_lang=...`, public-MacBook "Clear all keys" button)
- Test: `repo/web-flasher/tests/voice-config.test.mjs`

**Interfaces:**
- Consumes: `>ui_lang=...`, `>voice.status`, `>voice.*`, `>voice.test`, `@voice {...}` (Task 2).
- Produces: Static site in `web-flasher/` passing all upstream `web-flasher/tests/*.test.mjs` (including `vendor.test.mjs` CSP/integrity checks) plus `voice-config.test.mjs`.

- [ ] **Step 1: Write failing Node.js tests `repo/web-flasher/tests/voice-config.test.mjs`**

Test:
- `parseVoiceStatus('@voice {"ui_lang":"zh_hk","stt":"gemini","stt_key_set":true,"tts":"fish","tts_key_set":false}')` returns parsed object.
- `buildVoiceCommands(form)` emits exact ordered `>ui_lang=...`, `>voice.stt=...`, `>voice.stt_key=...` (only when non-empty or explicit clear), `>voice.tts=...`, `>voice.tts_key=...`, `>voice.tts_model=...`, `>voice.tts_voice=...`, `>voice.tts_region=...`, `>voice.tts_url=...` lines.
- `validateRelayUrl('http://example.com/tts')` rejects public cleartext HTTP, while `https://my-worker.workers.dev/tts` and `http://192.168.1.20:8000/tts` pass.
- `maskLogLine('>voice.tts_key=fish_super_secret_12345')` never contains `fish_super_secret_12345`.
- `boards.json` contains **exactly 1 entry**: `muse-waveshare-s3-175c`.

- [ ] **Step 2: Run Node.js test to verify it fails**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\web-flasher"
node --test tests/voice-config.test.mjs
```
Expected: FAIL with `ERR_MODULE_NOT_FOUND` for `../voice-config.js`.

- [ ] **Step 3: Implement `boards.json`, `flasher-core.js` masking, `voice-config.js`, `i18n.js` (`zh-HK`), `index.html`, and `page.js`**

- `web-flasher/boards.json`:
  ```json
  [
    {
      "board": "muse-waveshare-s3-175c",
      "name": "Waveshare ESP32-S3-Touch-AMOLED-1.75C (HK Cantonese Edition)",
      "usb": ["303a:1001"]
    }
  ]
  ```
- Keep `web-flasher/vendor/esp-web-tools/` completely untouched so `vendor.test.mjs` remains 100% green.
- Keep `<meta http-equiv="Content-Security-Policy" ...>` strictly `default-src 'self'; script-src 'self'; connect-src 'self'; ...` (no external CDN, no third-party fetch from browser).
- In `index.html` + `page.js`:
  - Step 1: Connect & Flash 1.75C + post-flash default UI language checkbox (`繁體中文（香港）` default checked) + collapsible pre-flash backup section.
  - Step 2: Muse SDK Token (`mgst_...`, default remember=OFF, plus "清除本頁所有金鑰" button for shared workshop MacBooks).
  - Step 3: Cantonese Voice Wizard (Read current status from gadget -> STT selector + Gemini Key + model -> TTS selector [Fish Audio / Azure zh-HK / OpenAI-compat Relay / Silent] + Key + Preset Voice dropdown + custom override -> "寫入語音設定到裝置" + "測試廣東話發聲").
  - Step 4: Device Settings (brightness, volume, wake word toggle) + concise Pairing & Gmail checklist.
- Update `web-flasher/stamp_modules.py` check (if `stamp_modules.py` stamps module imports for cache busting, ensure `voice-config.js` is included!).

- [ ] **Step 4: Run ALL Web Flasher tests and commit**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo\web-flasher"
node --test tests/*.test.mjs
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add web-flasher
git commit -m "feat(web-flasher): streamline to 1.75C 4-step HK bilingual workshop flasher with voice wizard"
```
Expected: ALL `web-flasher/tests/*.test.mjs` PASS (including `vendor.test.mjs` and `voice-config.test.mjs`).

---

### Task 8: Dedicated 1.75C GitHub Actions CI & GitHub Pages Deployment

**Files:**
- Create: `repo/.github/workflows/waveshare-175c.yml`
- Modify/Remove triggers on upstream multi-board workflows in `repo/.github/workflows/` (switch upstream `esp32.yml`, `linux.yml`, `beken.yml`, `zephyr.yml`, `xplat.yml` to `workflow_dispatch:` only so pushes to our personal fork ONLY run our fast 1.75C workflow and never burn runner time on 25 unrelated boards).

**Interfaces:**
- Consumes: `esp32/tools/verify_175c_safety.py` (Task 1), `esp32/tests/test_hk_*.py` (Tasks 2–4), `esp32/tests/test_muse_lang_hk.py` (Task 6), `web-flasher/tests/*.test.mjs` (Task 7), `web-flasher/make_manifest.py` (upstream).
- Produces: Live HTTPS Web Flasher at `https://kenair.github.io/hey-muse-175c-hk/` with freshly compiled `muse-waveshare-s3-175c` firmware + verified manifest.

- [ ] **Step 1: Create `.github/workflows/waveshare-175c.yml`**

Workflow jobs:
1. `verify`: `ubuntu-latest` — runs `gcc`-backed `test_verify_175c_safety.py`, `test_hk_voice_config.py`, `test_hk_tts_router.py`, `test_hk_stt_gemini.py`, `test_muse_lang_hk.py`, and `node --test web-flasher/tests/*.test.mjs`.
2. `build-175c` (`needs: verify`): `ubuntu-latest` inside `espressif/idf:v6.0.3`:
   - Builds `muse-waveshare-s3-175c` with `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;devices/sdkconfig.muse;devices/sdkconfig.muse-waveshare-s3-175c;devices/sdkconfig.muse-waveshare-s3-175c-wifi-portal;devices/sdkconfig.muse-wakeword;devices/sdkconfig.muse-cjk-noto-tc;devices/sdkconfig.muse-hk-workshop"`.
   - Runs `python3 esp32/tools/verify_175c_safety.py` with the pinned upstream `partitions_muse.csv` SHA-256! Build FAILS and refuses to publish if any anti-brick check fails!
   - Runs `python3 web-flasher/make_manifest.py <build_dir> site/firmware/muse-waveshare-s3-175c "Waveshare ESP32-S3-Touch-AMOLED-1.75C (HK Cantonese Edition)"`.
   - Uploads `site/` Pages artifact.
3. `deploy-pages` (`needs: build-175c`, `if: github.ref == 'refs/heads/main'`):
   - Uses `actions/deploy-pages@v4` to publish to GitHub Pages.

- [ ] **Step 2: Configure GitHub Pages source to `workflow` via `gh api` and push to `origin main`**

```powershell
Set-Location "v:\MCP\Cursor\Hey-Muse\repo"
git add .github/workflows
git commit -m "ci: add dedicated Waveshare 1.75C safety-gated build and Pages deploy workflow"
git push -u origin main
gh api -X POST repos/KenAir/hey-muse-175c-hk/pages -f build_type=workflow
gh run watch --exit-status
```
Expected: All 3 CI jobs (`verify`, `build-175c`, `deploy-pages`) finish GREEN, `SAFETY PASS` appears in build logs, and `https://kenair.github.io/hey-muse-175c-hk/` responds HTTP 200 with valid `firmware/muse-waveshare-s3-175c/manifest.json`.

---

### Task 9: Supervised Hardware Bring-Up & Workshop Acceptance Verification (User-in-the-Loop)

**Files:** None (live device verification against `https://kenair.github.io/hey-muse-175c-hk/`).

**Pre-conditions (MUST all be true before touching hardware):**
- Task 8 CI is 100% green (`SAFETY PASS` confirmed, `app.bin` size verified).
- User has confirmed their Waveshare 1.75C is connected via a data-capable USB cable on Windows/macOS Chrome or Edge.

- [ ] **Step 1: Backup existing working 1.75C flash (Gate 3)**
  Open `https://kenair.github.io/hey-muse-175c-hk/` in Chrome/Edge -> expand **備份目前裝置 Flash** -> pick a private local folder -> let verified backup complete before any write.
- [ ] **Step 2: Flash unified firmware & verify read-back**
  Click **Step 1 連接並燒錄** -> confirm ESP Web Tools completes, closes dialog, reads back `@version`, and sets `>ui_lang=zh_hk` (keeping existing NVS Wi-Fi/pairing intact!).
- [ ] **Step 3: Provision Token & Voice Keys via Step 2 & Step 3**
  Confirm existing SDK token (or enter `mgst_...`), enter Gemini API Key + Fish Audio API Key + Cantonese Voice ID -> click **寫入語音設定** -> verify `@voice` reports `stt_key_set: true`, `tts_key_set: true` -> click **測試廣東話發聲** and hear the device speak Cantonese!
- [ ] **Step 4: End-to-End Workshop Acceptance Matrix**
  Verify on real 1.75C:
  1. Settings -> **語言與語音**：toggle `繁體中文` ↔ `English` live without reboot/reflash, zero missing glyphs (no tofu boxes).
  2. Wake with `"Hey Muse"` -> speak Cantonese question -> verify Gemini transcript appears accurately -> Muse replies with Traditional Chinese captions -> Fish Audio speaks Cantonese -> tap screen interrupts playback cleanly.
  3. Toggle TTS mode on-device to `靜音` (captions only) and back to `Fish Audio`; test Azure or Relay if configured; toggle STT between `Gemini 廣東話` and `Muse 原生`.
  4. Ask Muse in Cantonese to check / summarize Gmail (verifying Muse Gmail Connector end-to-end).
  5. Confirm recovery readiness: verify the official `https://meta.github.io/muse-gadget-sdk/` still sees the board over USB if ever needed.
