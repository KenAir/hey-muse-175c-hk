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
EXPECTED_APP_OFFSET = 0x20000

# Canonical LF-normalized SHA-256 of upstream esp32/partitions_muse.csv
# (git show e09d853cb949c707c443a98f8463cd83226885dc:esp32/partitions_muse.csv).
DEFAULT_PARTITIONS_SHA256 = (
    "f6de2025523186e7f5a371cfbb2d2bf8ca61bf040339b2b230f8b54bb87c9718"
)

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
    "CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC": "y",
    "CONFIG_MUSE_HK_VOICE": "y",
    "CONFIG_MUSE_HK_TRANSIT": "y",
    "CONFIG_MUSE_HK_WEATHER": "y",
    "CONFIG_MUSE_DICTATION_FIELD": "y",
    "CONFIG_MUSE_CJK_FONT_NOTO_TC": "y",
    "CONFIG_MUSE_WAKEWORD_ENABLE": "y",
    "CONFIG_MUSE_UI_LANG_BILINGUAL_HK": "y",
    "CONFIG_MUSE_AVATAR_SYNC": "y",
    "CONFIG_MUSE_PIXEL_AVATAR": "y",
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


def sha256_normalized(path: Path) -> str:
    """Return SHA-256 hex digest with CRLF normalized to LF for cross-OS consistency."""
    return hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()


def audit_build(
    sdkconfig_path: Path,
    flasher_args_path: Path,
    app_bin_path: Path,
    partitions_path: Path,
    expected_partition_sha256: str | None = DEFAULT_PARTITIONS_SHA256,
) -> list[str]:
    errors: list[str] = []
    cfg = parse_sdkconfig(sdkconfig_path)

    for flag in FORBIDDEN_Y_FLAGS:
        if cfg.get(flag) == "y":
            errors.append(f"FORBIDDEN eFuse/security flag enabled: {flag}=y")

    for key, want in REQUIRED_EXACT.items():
        got = cfg.get(key)
        if got != want:
            errors.append(
                f"Required config mismatch for {key}: got {got!r}, want {want!r}"
            )

    if not app_bin_path.is_file():
        errors.append(f"Missing app.bin at {app_bin_path}")
    else:
        size = app_bin_path.stat().st_size
        if size <= 0 or size >= MAX_APP_BYTES:
            errors.append(
                f"app.bin size {size} bytes must be > 0 and < {MAX_APP_BYTES} bytes "
                "(4 MiB - 256 KiB headroom)"
            )

    fa = json.loads(flasher_args_path.read_text(encoding="utf-8"))
    chip = fa.get("extra_esptool_args", {}).get("chip")
    if chip != "esp32s3":
        errors.append(f"flasher_args chip mismatch: got {chip!r}, want 'esp32s3'")

    app_info = fa.get("app")
    app_offset_raw = app_info.get("offset") if isinstance(app_info, dict) else None
    if app_offset_raw is None:
        errors.append("flasher_args missing app.offset (expected '0x20000')")
    else:
        try:
            app_offset = int(str(app_offset_raw), 0)
        except ValueError:
            errors.append(
                f"Invalid flasher_args app.offset: got {app_offset_raw!r}, want '0x20000'"
            )
        else:
            if app_offset != EXPECTED_APP_OFFSET:
                errors.append(
                    f"flasher_args app.offset mismatch: got {app_offset_raw!r} "
                    f"(0x{app_offset:x}), want 0x{EXPECTED_APP_OFFSET:x}"
                )

    for off_str, fname in fa.get("flash_files", {}).items():
        try:
            off = int(off_str, 0)
        except ValueError:
            errors.append(f"Invalid flash_files offset {off_str!r} ({fname})")
            continue
        artifact = flasher_args_path.parent / fname
        size = artifact.stat().st_size if artifact.is_file() else 0
        end = off + max(size, 1)
        if off < NVS_END and end > NVS_START:
            errors.append(
                f"flash_files entry {off_str} ({fname}, range [0x{off:x}, 0x{end:x})) "
                f"overlaps NVS range [0x{NVS_START:x}, 0x{NVS_END:x})"
            )

    expected_sha = expected_partition_sha256 or DEFAULT_PARTITIONS_SHA256
    if not partitions_path.is_file():
        errors.append(f"Missing partitions file at {partitions_path}")
    else:
        actual = sha256_normalized(partitions_path)
        if actual.lower() != expected_sha.lower():
            errors.append(
                f"partitions_muse.csv SHA-256 changed: got {actual}, want {expected_sha}"
            )

    return errors


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Verify Waveshare 1.75C firmware build anti-brick invariants."
    )
    ap.add_argument("--sdkconfig", required=True, type=Path)
    ap.add_argument("--flasher-args", required=True, type=Path)
    ap.add_argument("--app-bin", required=True, type=Path)
    ap.add_argument("--partitions", required=True, type=Path)
    ap.add_argument(
        "--expected-partition-sha256",
        default=DEFAULT_PARTITIONS_SHA256,
        help="Expected LF-normalized SHA-256 of partitions_muse.csv (defaults to pinned upstream hash).",
    )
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
