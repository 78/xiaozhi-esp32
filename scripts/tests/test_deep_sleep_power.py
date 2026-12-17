"""Compile the real deep-sleep power-off helper against host stubs."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE = ROOT / "main/boards/common/deep_sleep_power.cc"


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def without_includes(source):
    return "\n".join(line for line in source.splitlines()
                     if not line.startswith(("#include", "#pragma once")))


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class DeepSleepPowerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.binary = str(pathlib.Path(cls.tmp.name) / "deep-sleep-test")
        source = r'''
#include <cassert>
#include <string>

#define SOC_PM_SUPPORT_EXT1_WAKEUP 1

using gpio_num_t = int;
using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr int ESP_EXT1_WAKEUP_ANY_LOW = 1;

bool deep_enabled = false, deep_nvs_present = false;
esp_err_t ext1_result = ESP_OK;
gpio_num_t pullup_pin = -1, pulldown_pin = -1;
unsigned long long ext1_mask = 0;
int ext1_mode = -1, deep_sleep_calls = 0;

void rtc_gpio_pullup_en(gpio_num_t pin) { pullup_pin = pin; }
void rtc_gpio_pulldown_dis(gpio_num_t pin) { pulldown_pin = pin; }
bool rtc_gpio_is_valid_gpio(gpio_num_t pin) { return pin >= 0 && pin < 46; }
#define GPIO_IS_VALID_GPIO(pin) ((pin) >= 0 && (pin) < 64)
esp_err_t esp_sleep_enable_ext1_wakeup(unsigned long long mask, int mode) {
    ext1_mask = mask;
    ext1_mode = mode;
    return ext1_result;
}
void esp_deep_sleep_start() { ++deep_sleep_calls; }
const char* esp_err_to_name(esp_err_t) { return "stub";
}
#define ESP_LOGE(tag, fmt, ...) ((void)0)
struct Settings {
    Settings(const char*, bool) {}
    // The web config toggle that gates this stage; must stay in sync with the
    // portal's NVS key. With no stored value the helper's default applies.
    bool GetBool(const char* key, bool fallback) {
        assert(std::string(key) == "deep_sleep");
        return deep_nvs_present ? deep_enabled : fallback;
    }
};
'''
        source += without_includes(SOURCE.read_text())
        source += r'''
int main(int argc, char** argv) {
    assert(argc == 2);
    std::string test = argv[1];
    const gpio_num_t button = 0;

    if (test == "default_sleeps") {
        // No stored toggle: power off still deep sleeps, so boards that
        // already slept at power off keep doing it after the update.
        assert(IsDeepSleepPowerOffEnabled());
        assert(TryPowerOffDeepSleep(button));
        assert(deep_sleep_calls == 1);
        return 0;
    }

    deep_nvs_present = true;
    if (test == "disabled") {
        assert(!IsDeepSleepPowerOffEnabled());
        assert(!TryPowerOffDeepSleep(button));
        // Nothing may be touched while the web config toggle is off.
        assert(pullup_pin == -1 && pulldown_pin == -1 && ext1_mask == 0);
        assert(deep_sleep_calls == 0);
        return 0;
    }

    deep_enabled = true;
    if (test == "invalid_button") {
        // A wake button that cannot wake must refuse the sleep before any
        // hardware access: the ext1 mask shift must never see it.
        assert(!TryPowerOffDeepSleep(-1));  // not a GPIO at all
        assert(!TryPowerOffDeepSleep(47));  // not RTC-capable: no ext1 wake
        assert(pullup_pin == -1 && pulldown_pin == -1 && ext1_mask == 0);
        assert(deep_sleep_calls == 0);
        return 0;
    }
    if (test == "enabled") {
        assert(TryPowerOffDeepSleep(button));
        // The wake source must be armed on the button alone, ANY_LOW.
        assert(pullup_pin == button && pulldown_pin == button);
        assert(ext1_mask == (1ULL << button));
        assert(ext1_mode == ESP_EXT1_WAKEUP_ANY_LOW);
        assert(deep_sleep_calls == 1);
        return 0;
    }
    if (test == "ext1_failure") {
        // A wake source that cannot be armed must refuse the sleep: the device
        // stays awake instead of becoming unrecoverable.
        ext1_result = 1;
        assert(!TryPowerOffDeepSleep(button));
        assert(deep_sleep_calls == 0);
        return 0;
    }
    assert(false);
}
'''
        subprocess.run(["c++", "-std=c++20", "-fsanitize=undefined",
                        "-fno-sanitize-recover=undefined", "-x", "c++", "-",
                        "-o", cls.binary], input=source, text=True, check=True)

    def run_case(self, name):
        subprocess.run([self.binary, name], check=True)

    def test_disabled_setting_never_touches_hardware(self):
        self.run_case("disabled")

    def test_default_keeps_deep_sleep_power_off(self):
        self.run_case("default_sleeps")

    def test_enabled_arms_ext1_on_the_button_only(self):
        self.run_case("enabled")

    def test_invalid_wake_button_refuses_to_sleep(self):
        self.run_case("invalid_button")

    def test_ext1_failure_refuses_to_sleep(self):
        self.run_case("ext1_failure")
