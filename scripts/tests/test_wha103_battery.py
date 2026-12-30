"""Check the real WHA103 estimate against stock samples and charge/discharge cycles."""

import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class Wha103BatteryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.binary = str(pathlib.Path(cls.tmp.name) / "wha103-battery-test")
        source = r'''
#include <cassert>
#include <string>
#include "battery_estimate.h"

int main(int argc, char** argv) {
    assert(argc == 2);
    std::string test = argv[1];
    if (test == "curve") {
        assert(Wha103BatteryPercentFromAdc(2450) == 0);
        assert(Wha103BatteryPercentFromAdc(2556) == 20);
        assert(Wha103BatteryPercentFromAdc(2662) == 40);
        assert(Wha103BatteryPercentFromAdc(2768) == 60);
        assert(Wha103BatteryPercentFromAdc(2874) == 80);
        assert(Wha103BatteryPercentFromAdc(3080) == 100);
        assert(Wha103BatteryPercentFromAdc(2963) == 88);
        assert(Wha103BatteryPercentFromAdc(2975) == 89);
        int previous = 0;
        for (int raw = 0; raw <= 4095; ++raw) {
            int level = Wha103BatteryPercentFromAdc(raw);
            assert(level >= previous && level >= 0 && level <= 100);
            previous = level;
        }
        return 0;
    }
    Wha103BatteryEstimate battery;
    auto sample = [&](int raw) {
        for (int i = 0; i < 3; ++i) battery.AddReading(raw);
    };
    if (test == "cycle") {
        battery.AddReading(2874);
        battery.AddReading(2874);
        assert(battery.level() == -1 && !battery.keep_awake());
        battery.AddReading(2874);
        assert(battery.level() == 80 && battery.keep_awake());
        sample(2821);
        assert(battery.level() == 70 && battery.keep_awake());
        sample(2768);
        assert(battery.level() == 60 && !battery.keep_awake());
        sample(2821);
        assert(battery.level() == 70 && !battery.keep_awake());
        sample(2874);
        assert(battery.keep_awake());
        return 0;
    }
    if (test == "failure") {
        sample(2874);
        assert(battery.keep_awake());
        for (int bad : {0, 4095}) {
            battery.AddReading(bad);
            assert(battery.level() == -1 && !battery.keep_awake());
            battery.AddReading(2874);
            battery.AddReading(2874);
            assert(battery.level() == -1);
            battery.AddReading(2874);
            assert(battery.level() == 80 && battery.keep_awake());
        }
        battery.Invalidate();
        assert(battery.level() == -1 && !battery.keep_awake());
        sample(2821);
        assert(battery.level() == 70 && !battery.keep_awake());
        return 0;
    }
    assert(false);
}
'''
        subprocess.run(
            ["c++", "-std=c++20", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-x", "c++", "-",
             "-I", str(ROOT / "main/boards/wha103-local"), "-o", cls.binary],
            input=source, text=True, check=True,
        )

    def test_original_samples_and_monotonic_bounded_curve(self):
        subprocess.run([self.binary, "curve"], check=True)

    def test_smoothed_charge_discharge_cycle_retains_middle_range_policy(self):
        subprocess.run([self.binary, "cycle"], check=True)

    def test_invalid_sensor_data_clears_estimate_and_requires_fresh_readings(self):
        subprocess.run([self.binary, "failure"], check=True)
