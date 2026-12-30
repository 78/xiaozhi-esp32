"""Check the real WHA103 estimate and its PowerSaveTimer::SetEnabled integration."""

import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
COMMON = ROOT / "main/boards/common"


def without_includes(source):
    return "\n".join(line for line in source.splitlines()
                     if not line.startswith(("#include", "#pragma once")))


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class Wha103BatteryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.binary = str(pathlib.Path(cls.tmp.name) / "wha103-battery-test")
        source = r'''
#include <array>
#include <cassert>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_TIMER_TASK = 0;
#define ESP_LOGI(...)
#define ESP_ERROR_CHECK(result) assert((result) == ESP_OK)
#define pdMS_TO_TICKS(ms) (ms)
void vTaskDelay(int) {}

struct esp_timer_create_args_t {
    void (*callback)(void*);
    void* arg;
    int dispatch_method;
    const char* name;
    bool skip_unhandled_events;
};
struct Timer {
    esp_timer_create_args_t args;
    bool active = false;
};
using esp_timer_handle_t = Timer*;
std::vector<Timer*> timers;
int esp_timer_create(const esp_timer_create_args_t* args, Timer** timer) {
    *timer = new Timer{*args};
    timers.push_back(*timer);
    return ESP_OK;
}
int esp_timer_start_periodic(Timer* timer, int64_t period) {
    assert(!timer->active && period == 1000000);
    timer->active = true;
    return ESP_OK;
}
int esp_timer_stop(Timer* timer) { timer->active = false; return ESP_OK; }
int esp_timer_delete(Timer* timer) { delete timer; return ESP_OK; }

struct esp_pm_config_t {
    int max_freq_mhz;
    int min_freq_mhz;
    bool light_sleep_enable;
};
bool light_sleep_enabled = false;
int esp_pm_configure(const esp_pm_config_t* config) {
    light_sleep_enabled = config->light_sleep_enable;
    return ESP_OK;
}
using gpio_num_t = int;
constexpr gpio_num_t GPIO_NUM_NC = -1;
bool TryPowerOffDeepSleep(gpio_num_t) { return false; }

bool sleep_allowed = true;
int dim_minutes = -1;
int off_minutes = -1;
struct Settings {
    Settings(const char*, bool) {}
    bool GetBool(const char* key, bool) {
        if (std::string(key) == "sleep_mode") return sleep_allowed;
        return false;
    }
    int GetInt(const char* key, int fallback) {
        std::string k(key);
        if (k == "sleep_dim_min") return dim_minutes;
        if (k == "sleep_off_min") return off_minutes;
        return fallback;
    }
};
bool wake_word_running = true;
struct AudioService {
    bool IsWakeWordRunning() { return wake_word_running; }
    void EnableWakeWordDetection(bool enable) { wake_word_running = enable; }
};
struct Codec { void EnableInput(bool) {} };
struct Board {
    static Board& GetInstance() { static Board board; return board; }
    Codec* GetAudioCodec() { return nullptr; }
};
struct Application {
    AudioService audio;
    static Application& GetInstance() { static Application app; return app; }
    bool CanEnterSleepMode() { return true; }
    AudioService& GetAudioService() { return audio; }
};
void Tick(int seconds) {
    for (int s = 0; s < seconds; ++s) {
        for (auto* t : timers) {
            if (t->active) t->args.callback(t->args.arg);
        }
    }
}
'''
        source += without_includes((COMMON / "power_save_timer.h").read_text())
        source += without_includes((COMMON / "power_save_timer.cc").read_text())
        source += r'''
#include "battery_estimate.h"

int main(int argc, char** argv) {
    assert(argc == 2);
    std::string test = argv[1];
    if (test == "curve") {
        assert(Wha103BatteryPercentFromMillivolts(3350) == 0);
        assert(Wha103BatteryPercentFromMillivolts(3550) == 10);
        assert(Wha103BatteryPercentFromMillivolts(3680) == 20);
        assert(Wha103BatteryPercentFromMillivolts(3760) == 40);
        assert(Wha103BatteryPercentFromMillivolts(3850) == 60);
        assert(Wha103BatteryPercentFromMillivolts(3990) == 80);
        assert(Wha103BatteryPercentFromMillivolts(4160) == 100);
        assert(Wha103BatteryPercentFromMillivolts(3952) == 74);
        assert(Wha103BatteryPercentFromMillivolts(4021) == 83);
        assert(Wha103BatteryPercentFromMillivolts(4044) == 86);
        int previous = 0;
        for (int mv = 0; mv <= 5500; ++mv) {
            int level = Wha103BatteryPercentFromMillivolts(mv);
            assert(level >= previous && level >= 0 && level <= 100);
            previous = level;
        }
        return 0;
    }
    Wha103BatteryEstimate battery;
    auto sample = [&](int mv) {
        for (int i = 0; i < 3; ++i) battery.AddReading(mv);
    };
    if (test == "cycle") {
        battery.AddReading(3990);
        battery.AddReading(3990);
        assert(battery.level() == -1 && battery.millivolts() == -1 && !battery.keep_awake());
        battery.AddReading(3990);
        assert(battery.level() == 80 && battery.millivolts() == 3990 && battery.keep_awake());
        sample(3920);
        assert(battery.level() == 70 && battery.millivolts() == 3920 && battery.keep_awake());
        sample(3850);
        assert(battery.level() == 60 && battery.millivolts() == 3850 && !battery.keep_awake());
        sample(3920);
        assert(battery.level() == 70 && battery.millivolts() == 3920 && !battery.keep_awake());
        sample(3990);
        assert(battery.millivolts() == 3990 && battery.keep_awake());
        return 0;
    }
    if (test == "failure") {
        sample(3990);
        assert(battery.keep_awake());
        for (int bad : {0, 2499, 5001}) {
            battery.AddReading(bad);
            assert(battery.level() == -1 && battery.millivolts() == -1 && !battery.keep_awake());
            battery.AddReading(3990);
            battery.AddReading(3990);
            assert(battery.level() == -1 && battery.millivolts() == -1);
            battery.AddReading(3990);
            assert(battery.level() == 80 && battery.millivolts() == 3990 && battery.keep_awake());
        }
        battery.Invalidate();
        assert(battery.level() == -1 && battery.millivolts() == -1 && !battery.keep_awake());
        sample(3920);
        assert(battery.level() == 70 && battery.millivolts() == 3920 && !battery.keep_awake());
        return 0;
    }
    if (test == "power_save_set_enabled") {
        timers.clear();
        wake_word_running = true;
        light_sleep_enabled = false;
        sleep_allowed = true;
        dim_minutes = -1;
        off_minutes = -1;

        PowerSaveTimer timer(160, 300);
        int entered = 0, exited = 0;
        timer.OnEnterSleepMode([&]() { ++entered; });
        timer.OnExitSleepMode([&]() { ++exited; });
        timer.SetEnabled(true);

        // Start in sleep mode so we verify high charge wakes the board and stops the 1 Hz timer.
        Tick(300);
        assert(entered == 1 && light_sleep_enabled && !wake_word_running);

        sample(3990);  // 80% -> keep_awake = true
        timer.SetEnabled(!battery.keep_awake());
        assert(exited == 1 && !light_sleep_enabled && wake_word_running);
        assert(!timers[0]->active);

        // Portal updates saved while inhibited apply immediately on re-enable.
        dim_minutes = 1;  // 60 s instead of 300 s default
        Tick(600);
        assert(entered == 1);

        sample(3850);  // 60% -> keep_awake = false
        timer.SetEnabled(!battery.keep_awake());
        assert(timers[0]->active);
        Tick(59);
        assert(entered == 1);
        Tick(1);
        assert(entered == 2 && light_sleep_enabled && !wake_word_running);
        return 0;
    }
    assert(false);
}
'''
        subprocess.run(
            ["c++", "-std=c++20", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-x", "c++", "-",
             "-I", str(ROOT / "main/boards/wha103"), "-o", cls.binary],
            input=source, text=True, check=True,
        )

    def test_original_samples_and_monotonic_bounded_curve(self):
        subprocess.run([self.binary, "curve"], check=True)

    def test_smoothed_charge_discharge_cycle_retains_middle_range_policy(self):
        subprocess.run([self.binary, "cycle"], check=True)

    def test_invalid_sensor_data_clears_estimate_and_requires_fresh_readings(self):
        subprocess.run([self.binary, "failure"], check=True)

    def test_high_charge_stops_timer_and_low_charge_applies_portal_settings(self):
        subprocess.run([self.binary, "power_save_set_enabled"], check=True)
