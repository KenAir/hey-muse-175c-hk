from __future__ import annotations

import json
import subprocess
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
    "CONFIG_MUSE_HK_TRANSIT=y",
    "CONFIG_MUSE_HK_WEATHER=y",
    "CONFIG_MUSE_DICTATION_FIELD=y",
    "CONFIG_MUSE_CJK_FONT_NOTO_TC=y",
    "CONFIG_MUSE_WAKEWORD_ENABLE=y",
    "CONFIG_MUSE_UI_LANG_BILINGUAL_HK=y",
    "CONFIG_MUSE_AVATAR_SYNC=y",
    "CONFIG_MUSE_PIXEL_AVATAR=y",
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
        self.script = Path(__file__).resolve().parents[1] / "tools" / "verify_175c_safety.py"

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def _write_inputs(
        self,
        sdkconfig_text: str = SAFE_SDKCONFIG,
        flasher_args: dict | None = None,
        app_size: int | None = 2_500_000,
        partitions_path: Path | None = None,
    ) -> tuple[Path, Path, Path, Path]:
        sdk = self.root / "sdkconfig"
        sdk.write_text(sdkconfig_text, encoding="utf-8")
        fa = self.root / "flasher_args.json"
        fa.write_text(
            json.dumps(SAFE_FLASHER_ARGS if flasher_args is None else flasher_args),
            encoding="utf-8",
        )
        app = self.root / "app.bin"
        if app_size is not None:
            app.write_bytes(b"\x00" * app_size)
        elif app.exists():
            app.unlink()
        parts = self.partitions if partitions_path is None else partitions_path
        return sdk, fa, app, parts

    def _run_case(
        self,
        sdkconfig_text: str,
        flasher_args: dict,
        app_size: int | None,
        partitions_path: Path | None = None,
        expected_partition_sha256: str | None = None,
    ) -> list[str]:
        sdk, fa, app, parts = self._write_inputs(
            sdkconfig_text, flasher_args, app_size, partitions_path
        )
        return verifier.audit_build(
            sdk,
            fa,
            app,
            parts,
            expected_partition_sha256=expected_partition_sha256,
        )

    def test_known_good_passes(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertEqual(errors, [])

    def test_forbids_nvs_encryption(self) -> None:
        bad = SAFE_SDKCONFIG.replace(
            "# CONFIG_NVS_ENCRYPTION is not set", "CONFIG_NVS_ENCRYPTION=y"
        )
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("CONFIG_NVS_ENCRYPTION" in e for e in errors), errors)

    def test_forbids_secure_boot_and_flash_encryption(self) -> None:
        bad = SAFE_SDKCONFIG + "\nCONFIG_SECURE_BOOT=y\nCONFIG_SECURE_FLASH_ENC_ENABLED=y\n"
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("CONFIG_SECURE_BOOT" in e for e in errors), errors)
        self.assertTrue(
            any("CONFIG_SECURE_FLASH_ENC_ENABLED" in e for e in errors), errors
        )

    def test_rejects_oversized_app_bin(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 4_000_000)
        self.assertTrue(any("app.bin" in e for e in errors), errors)

    def test_rejects_app_bin_at_exact_limit(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 3_932_160)
        self.assertTrue(any("app.bin" in e for e in errors), errors)

    def test_accepts_app_bin_just_below_limit(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 3_932_159)
        self.assertEqual(errors, [])

    def test_requires_mbedtls_external_mem_alloc(self) -> None:
        bad = SAFE_SDKCONFIG.replace(
            "CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y",
            "# CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC is not set",
        )
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(
            any("CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC" in e for e in errors), errors
        )

    def test_requires_pixel_avatar_flags(self) -> None:
        bad = SAFE_SDKCONFIG.replace(
            "CONFIG_MUSE_PIXEL_AVATAR=y",
            "# CONFIG_MUSE_PIXEL_AVATAR is not set",
        )
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("CONFIG_MUSE_PIXEL_AVATAR" in e for e in errors), errors)

    def test_rejects_missing_app_bin(self) -> None:
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, None)
        self.assertTrue(any("app.bin" in e for e in errors), errors)

    def test_rejects_nvs_offset_in_flash_files(self) -> None:
        bad_fa = json.loads(json.dumps(SAFE_FLASHER_ARGS))
        bad_fa["flash_files"]["0x11000"] = "nvs.bin"
        errors = self._run_case(SAFE_SDKCONFIG, bad_fa, 2_500_000)
        self.assertTrue(any("0x11000" in e or "NVS" in e for e in errors), errors)

    def test_rejects_partition_table_overlapping_nvs(self) -> None:
        pt_path = self.root / "partition_table" / "partition-table.bin"
        pt_path.parent.mkdir(parents=True, exist_ok=True)
        pt_path.write_bytes(b"\x00" * 5000)
        errors = self._run_case(SAFE_SDKCONFIG, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(
            any("partition-table.bin" in e and "NVS" in e for e in errors), errors
        )

    def test_rejects_wrong_app_offset(self) -> None:
        bad_fa = json.loads(json.dumps(SAFE_FLASHER_ARGS))
        bad_fa["app"]["offset"] = "0x30000"
        errors = self._run_case(SAFE_SDKCONFIG, bad_fa, 2_500_000)
        self.assertTrue(
            any("app.offset" in e and "0x30000" in e for e in errors), errors
        )

    def test_rejects_wrong_chip(self) -> None:
        bad_fa = json.loads(json.dumps(SAFE_FLASHER_ARGS))
        bad_fa["extra_esptool_args"]["chip"] = "esp32c6"
        errors = self._run_case(SAFE_SDKCONFIG, bad_fa, 2_500_000)
        self.assertTrue(any("esp32c6" in e or "chip" in e for e in errors), errors)

    def test_requires_bilingual_hk(self) -> None:
        bad = SAFE_SDKCONFIG.replace(
            "CONFIG_MUSE_UI_LANG_BILINGUAL_HK=y",
            "# CONFIG_MUSE_UI_LANG_BILINGUAL_HK is not set",
        )
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(
            any("CONFIG_MUSE_UI_LANG_BILINGUAL_HK" in e for e in errors), errors
        )

    def test_requires_hk_weather(self) -> None:
        bad = SAFE_SDKCONFIG.replace(
            "CONFIG_MUSE_HK_WEATHER=y",
            "# CONFIG_MUSE_HK_WEATHER is not set",
        )
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(
            any("CONFIG_MUSE_HK_WEATHER" in e for e in errors), errors
        )

    def test_rejects_wrong_board(self) -> None:
        bad = SAFE_SDKCONFIG.replace(
            "CONFIG_MUSE_BOARD_WAVESHARE_S3_175C=y",
            "# CONFIG_MUSE_BOARD_WAVESHARE_S3_175C is not set",
        )
        errors = self._run_case(bad, SAFE_FLASHER_ARGS, 2_500_000)
        self.assertTrue(any("WAVESHARE_S3_175C" in e for e in errors), errors)

    def test_rejects_tampered_partitions_by_default(self) -> None:
        tampered = self.root / "partitions_muse.csv"
        original = self.partitions.read_text(encoding="utf-8")
        self.assertIn("0xC000", original)
        tampered.write_text(original.replace("0xC000", "0xD000", 1), encoding="utf-8")
        errors = self._run_case(
            SAFE_SDKCONFIG,
            SAFE_FLASHER_ARGS,
            2_500_000,
            partitions_path=tampered,
        )
        self.assertTrue(
            any("partitions_muse.csv" in e and "SHA-256" in e for e in errors),
            errors,
        )

    def test_cli_uses_default_partition_sha256(self) -> None:
        sdk, fa, app, parts = self._write_inputs()
        ok = subprocess.run(
            [
                sys.executable,
                str(self.script),
                "--sdkconfig",
                str(sdk),
                "--flasher-args",
                str(fa),
                "--app-bin",
                str(app),
                "--partitions",
                str(parts),
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )
        self.assertEqual(ok.returncode, 0, ok.stderr)
        self.assertIn("SAFETY PASS", ok.stdout)

        tampered = self.root / "partitions_tampered.csv"
        tampered.write_text(
            self.partitions.read_text(encoding="utf-8").replace("0xC000", "0xD000", 1),
            encoding="utf-8",
        )
        bad = subprocess.run(
            [
                sys.executable,
                str(self.script),
                "--sdkconfig",
                str(sdk),
                "--flasher-args",
                str(fa),
                "--app-bin",
                str(app),
                "--partitions",
                str(tampered),
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("SAFETY FAIL", bad.stderr)
        self.assertIn("SHA-256", bad.stderr)


if __name__ == "__main__":
    unittest.main()
