#include "candis_battery.h"
#include "candis_power_key.h"
#include "candis_usb_console.h"

#include <bsp/candis_power.h>
#include <cassert>
#include <cstring>
#include <functional>

namespace {
struct EndTask {};
void (*entry)(void*);
void* context;
std::function<void(TickType_t)> on_wait;
std::function<void()> after_poll;

candis_supply_state_t supply{};
int supply_error = ESP_OK, soc_error = ESP_OK;
uint32_t flags = 0, enabled = 0;
constexpr uint32_t kKey =
    TG28_ESP_IRQ_PWRON_FALLING | TG28_ESP_IRQ_PWRON_RISING | TG28_ESP_IRQ_PWRON_LONG;
constexpr uint32_t kTap = TG28_ESP_IRQ_PWRON_FALLING | TG28_ESP_IRQ_PWRON_RISING;
constexpr uint32_t kForeign = TG28_ESP_IRQ_BAT_OVP | TG28_ESP_IRQ_BAT_HOT_CHARGE;
bool fail_ack = false, clear_on_error = false, rtc_low = false;

void RunTask() {
    try {
        entry(context);
        assert(false);
    } catch (const EndTask&) {
    }
}

void TestSupply() {
    CandisBattery battery;
    bool enabled_timer = false;
    int transitions = 0;
    battery.Start([&](bool discharging) {
        assert(discharging != enabled_timer);
        enabled_timer = discharging;
        ++transitions;
    });
    struct Sample {
        bool vbus, present, system_on, charging;
        int read, soc;
        bool expect_power, expect_percent;
    };
    constexpr Sample samples[] = {
        {true, false, true, false, ESP_OK, ESP_FAIL, false, false},
        {false, true, true, false, ESP_OK, ESP_FAIL, true, false},
        {false, true, true, false, ESP_OK, ESP_OK, true, true},
        {true, true, true, true, ESP_OK, ESP_FAIL, false, false},
        {false, true, true, false, ESP_FAIL, ESP_OK, false, false},
        {false, false, true, false, ESP_OK, ESP_OK, false, false},
        {false, true, false, false, ESP_OK, ESP_OK, false, true},
        {false, true, true, true, ESP_OK, ESP_OK, false, true},
        {false, true, true, false, ESP_OK, ESP_OK, true, true},
        {false, true, true, false, ESP_FAIL, ESP_OK, false, true},
    };
    size_t index = 0;
    auto load_sample = [&] {
        const auto& s = samples[index];
        supply = {.vbus_good = s.vbus,
                  .system_on = s.system_on,
                  .battery_present = s.present,
                  .battery_charging = s.charging};
        supply_error = s.read;
        soc_error = s.soc;
    };
    load_sample();
    after_poll = [&] {
        const auto& s = samples[index];
        assert(enabled_timer == s.expect_power);
        assert(CandisBattery::IsOnBatteryPower() == s.expect_power);
        int percent;
        bool charging, discharging;
        assert(battery.GetLevel(percent, charging, discharging) == s.expect_percent);
        if (s.expect_percent && s.read == ESP_OK) {
            assert(percent == 64 && charging == s.charging && discharging == s.expect_power);
        }
        if (++index == std::size(samples))
            throw EndTask{};
        load_sample();
    };
    RunTask();
    assert(transitions == 4);
}

void TestKeys(bool boot_error) {
    CandisPowerKey key(0);
    int down = 0, taps = 0, holds = 0;
    key.OnPress([&] { ++down; });
    key.OnShortPress([&] { ++taps; });
    key.OnLongPress([&] { ++holds; });
    flags = kForeign | kTap;
    fail_ack = boot_error;
    assert(key.Start() == ESP_OK);
    assert((flags & kForeign) == kForeign);
    unsigned step = 0;
    on_wait = [&](TickType_t wait) {
        switch (step++) {
            case 0:
                break;  // Initial notification. Finish draining any old boot gesture.
            case 1:
                assert(wait != portMAX_DELAY && taps == 0 && down == 0);
                flags |= kTap;
                fail_ack = true;  // The first write never reaches the chip.
                break;
            case 2:
                assert(wait != portMAX_DELAY && taps == 0 && (flags & kTap) == kTap);
                break;
            case 3:
                assert(taps == 1 && down == 1 && flags == kForeign);
                flags = kKey;                      // Another consumer has handled the faults.
                fail_ack = clear_on_error = true;  // This write succeeds but its reply is lost.
                break;
            case 4:
                assert(flags == 0 && holds == 0 && wait != portMAX_DELAY);
                break;
            case 5:
                assert(taps == 1 && holds == 1 && down == 2 && wait == portMAX_DELAY);
                rtc_low = true;
                break;
            case 6:
                assert(wait != portMAX_DELAY);
                flags |= kTap;
                break;
            default:
                assert(taps == 2 && holds == 1 && down == 3);
                throw EndTask{};
        }
    };
    RunTask();
}
}  // namespace

int xTaskCreate(void (*fn)(void*), const char*, int, void* arg, int, TaskHandle_t* task) {
    entry = fn;
    context = arg;
    if (task)
        *task = arg;
    return pdPASS;
}
void vTaskDelay(TickType_t) { after_poll(); }
void xTaskNotifyWait(uint32_t, uint32_t, uint32_t*, TickType_t wait) { on_wait(wait); }
int gpio_get_level(int) { return !rtc_low && !flags; }
int i2c_master_get_bus_handle(int, i2c_master_bus_handle_t* bus) {
    *bus = &supply;
    return ESP_OK;
}
uint32_t CandisUsbConsoleOpenCount() { return 0; }
esp_err_t candis_power_read_supply(candis_supply_state_t* result) {
    if (supply_error == ESP_OK)
        *result = supply;
    return supply_error;
}
esp_err_t candis_power_ensure_default_charge() { return ESP_OK; }
esp_err_t tg28_esp_open(tg28_esp_t* pmu, i2c_master_bus_handle_t bus, const tg28_esp_config_t*) {
    pmu->device = bus;
    return ESP_OK;
}
esp_err_t tg28_esp_close(tg28_esp_t* pmu) {
    pmu->device = nullptr;
    return ESP_OK;
}
esp_err_t tg28_esp_read_soc(const tg28_esp_t*, uint8_t* result) {
    *result = 64;
    return soc_error;
}
esp_err_t tg28_esp_read_power_key(const tg28_esp_t*, tg28_esp_power_key_t*) { return ESP_OK; }
esp_err_t tg28_esp_request_power(const tg28_esp_t*, tg28_esp_power_command_t) { return ESP_OK; }
esp_err_t tg28_esp_update_irq_events(const tg28_esp_t*, uint32_t bits, bool enable) {
    assert(bits == kKey && enable);
    enabled = bits;
    return ESP_OK;
}
esp_err_t tg28_esp_read_irq_enable(const tg28_esp_t*, tg28_esp_irq_t* out) {
    out->bank[1] = enabled >> 8;
    return ESP_OK;
}
esp_err_t tg28_esp_read_irq(const tg28_esp_t*, tg28_esp_irq_t* out) {
    for (unsigned i = 0; i < 3; ++i)
        out->bank[i] = flags >> (8 * i);
    return ESP_OK;
}
esp_err_t tg28_esp_ack_events(const tg28_esp_t*, uint32_t bits) {
    assert(bits && !(bits & ~kKey));
    if (!fail_ack || clear_on_error)
        flags &= ~bits;
    if (fail_ack) {
        fail_ack = false;
        return ESP_FAIL;
    }
    return ESP_OK;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    if (!std::strcmp(argv[1], "supply"))
        TestSupply();
    else
        TestKeys(!std::strcmp(argv[1], "boot"));
}
