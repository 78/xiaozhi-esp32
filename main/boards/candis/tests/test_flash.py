"""Check the Candis flash package and migration modes without a device."""

import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock
import zipfile


spec = importlib.util.spec_from_file_location("candis_flash", Path(__file__).resolve().parents[1] / "flash.py")
flash = importlib.util.module_from_spec(spec)
spec.loader.exec_module(flash)


class FlashTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.archive = self.root / "release.zip"
        self.build = self.root / "build"
        (self.build / "config").mkdir(parents=True)
        (self.build / "config/sdkconfig.json").write_text(
            json.dumps({"IDF_TARGET": "esp32s31", "BOARD_TYPE_CANDIS": True})
        )
        self.paths = {
            0x2000: "bootloader/bootloader.bin", 0x8000: "partition_table/partition-table.bin",
            0xD000: "ota_data_initial.bin", 0x20000: "xiaozhi.bin", 0x800000: "generated_assets.bin",
        }
        self.images = {offset: name.encode() for offset, name in self.paths.items()}
        merged = bytearray(b"\xff") * (0x800000 + len(self.images[0x800000]))
        for offset, name in self.paths.items():
            path = self.build / name
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(self.images[offset])
            merged[offset:offset + len(self.images[offset])] = self.images[offset]
        (self.build / "merged-binary.bin").write_bytes(merged)
        manifest = {"flash_files": {hex(k): v for k, v in self.paths.items()}}
        (self.build / "flasher_args.json").write_text(json.dumps(manifest))

    def test_extracted_package_matches_build_and_checksums(self):
        flash.package_build(self.build, self.archive)
        extracted = self.root / "extracted"
        with zipfile.ZipFile(self.archive) as archive:
            archive.extractall(extracted)
        self.assertEqual(flash.load_build(extracted), self.images)
        self.assertEqual((extracted / "flash.py").read_bytes(), Path(flash.__file__).read_bytes())
        expected = set(self.paths.values()) | {"config/sdkconfig.json", "flasher_args.json", "flash.py", "merged-binary.bin"}
        checks = (extracted / "SHA256SUMS").read_text().splitlines()
        self.assertEqual(len(checks), len(expected))
        for line in checks:
            digest, name = line.split("  ")
            expected.remove(name)
            self.assertEqual(hashlib.sha256((extracted / name).read_bytes()).hexdigest(), digest)
        self.assertFalse(expected)

    def test_stale_merge_and_missing_resource_preserve_existing_package(self):
        self.archive.write_bytes(b"previous")
        with (self.build / "merged-binary.bin").open("r+b") as merged:
            merged.seek(0x20000)
            merged.write(b"!")
        with self.assertRaises(ValueError):
            flash.package_build(self.build, self.archive)
        (self.build / self.paths[0x800000]).unlink()
        with self.assertRaises(FileNotFoundError):
            flash.package_build(self.build, self.archive)
        self.assertEqual(self.archive.read_bytes(), b"previous")

    def test_flash_modes_on_foreign_partition_table(self):
        device = SimpleNamespace(device=str(self.root), pid=0x4001, vid=0x303A, serial_number="001122334455")
        with (
            mock.patch.object(flash, "enter_rom", return_value=device),
            mock.patch.object(flash, "esptool", autospec=True) as tool,
            mock.patch.object(flash, "detect_flash_size", return_value="16MB"),
            mock.patch.object(flash, "comports", return_value=[device]),
        ):
            chip = tool.detect_chip.return_value.__enter__.return_value
            chip.CHIP_NAME = "ESP32-S31"
            chip.read_mac.return_value = bytes.fromhex(device.serial_number)
            stub = tool.run_stub.return_value
            stub.read_reg.return_value = 0
            tool.read_flash.return_value = b"foreign table"
            with self.assertRaises(ValueError):
                flash.update(device, self.images, True, full=True)
            flash.enter_rom.assert_not_called()
            for check_only in (True, False):
                with self.subTest(check_only=check_only):
                    stub.read_reg.side_effect = [4, 0]
                    with self.assertRaisesRegex(ValueError, "partition table differs"):
                        flash.update(device, self.images, check_only)
                    stub.write_reg.assert_called_once_with(0x20700008, 0, 4)
                    tool.reset_chip.assert_called_once_with(stub, "watchdog-reset")
                    flash.comports.assert_called_once()
                    tool.erase_flash.assert_not_called()
                    tool.write_flash.assert_not_called()
                    tool.reset_mock()
                    flash.comports.reset_mock()

            stub.read_reg.side_effect = None
            rom = SimpleNamespace(device=str(self.root), pid=0x0020)
            with self.assertRaisesRegex(ValueError, "partition table differs"):
                flash.update(rom, self.images, True)
            tool.reset_chip.assert_not_called()

            chip.read_mac.return_value = bytes.fromhex("fedcba654321")
            with self.assertRaisesRegex(ValueError, "ROM identity differs"):
                flash.update(device, self.images, False)
            tool.reset_chip.assert_not_called()
            chip.read_mac.return_value = bytes.fromhex(device.serial_number)

            tool.write_flash.side_effect = OSError("write interrupted")
            with self.assertRaisesRegex(OSError, "write interrupted"):
                flash.update(device, self.images, False, full=True)
            tool.reset_chip.assert_not_called()
            tool.reset_mock()
            tool.write_flash.side_effect = None
            flash.update(device, self.images, False, full=True)
            segments = sorted(self.images.items())
            tool.erase_flash.assert_called_once_with(stub)
            tool.write_flash.assert_called_once_with(stub, segments, no_progress=True)
            tool.verify_flash.assert_called_once_with(stub, segments)
            tool.reset_chip.assert_called_once_with(stub, "watchdog-reset")

    def test_cli_passes_selected_flash_mode(self):
        device = SimpleNamespace(device="/dev/test-candis")
        modes = (([], False, False), (["--check-only"], True, False), (["--full"], False, True))
        for options, check_only, full in modes:
            argv = ["flash.py", "--port", device.device, "--build-dir", str(self.build), *options]
            with (
                self.subTest(options=options),
                mock.patch.object(sys, "argv", argv),
                mock.patch.object(flash, "comports", return_value=[device]),
                mock.patch.object(flash, "update") as update,
            ):
                flash.main()
                update.assert_called_once_with(device, self.images, check_only=check_only, full=full)
