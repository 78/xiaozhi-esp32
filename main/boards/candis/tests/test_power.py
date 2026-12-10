"""Run the battery and PWRON tasks against simulated PMU and GPIO events."""

from pathlib import Path
import subprocess
import tempfile
import unittest


BOARD = Path(__file__).resolve().parents[1]
COMPONENTS = BOARD.parents[2] / "managed_components"


class PowerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        root = Path(directory.name)
        for name in ("bsp/candis.h", "driver/gpio.h", "driver/i2c_master.h", "esp_check.h",
                     "esp_err.h", "esp_log.h", "freertos/FreeRTOS.h", "freertos/task.h"):
            header = root / name
            header.parent.mkdir(parents=True, exist_ok=True)
            header.write_text('#include "power_host_stubs.h"\n')
        cls.exe = root / "power"
        subprocess.run([
            "c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
            "-I", str(root), "-I", str(BOARD / "tests"), "-I", str(BOARD),
            "-I", str(COMPONENTS / "jlclab__candis/include"),
            "-I", str(COMPONENTS / "jlclab__tg28-esp/include"),
            str(BOARD / "candis_battery.cc"), str(BOARD / "candis_power_key.cc"),
            str(BOARD / "tests/power_host.cc"), "-o", str(cls.exe),
        ], check=True)

    def test_supply_without_soc_and_at_shutdown(self):
        subprocess.run([self.exe, "supply"], check=True)

    def test_keys_on_shared_line_and_ack_retries(self):
        subprocess.run([self.exe, "keys"], check=True)

    def test_failed_startup_ack_discards_boot_gesture(self):
        subprocess.run([self.exe, "boot"], check=True)
