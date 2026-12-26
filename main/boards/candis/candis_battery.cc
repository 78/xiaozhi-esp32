#include "candis_battery.h"

#include "candis_usb_console.h"
#include "config.h"

#include <esp_log.h>
#include <bsp/candis.h>
#include <bsp/candis_power.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <tg28_esp.h>
#include <utility>

namespace {
constexpr char kTag[] = "CandisBattery";

bool Discharging(const candis_supply_state_t& supply) {
    return supply.system_on && supply.battery_present && !supply.vbus_good &&
           !supply.battery_charging;
}
}  // namespace

void CandisBattery::Start(std::function<void(bool)> on_battery_power_changed) {
    if (started_.exchange(true)) {
        return;
    }
    on_battery_power_changed_ = std::move(on_battery_power_changed);
    if (xTaskCreate(TaskEntry, "candis_batt", 3072, this, 2, nullptr) != pdPASS) {
        started_.store(false);
        ESP_LOGE(kTag, "Cannot start battery monitor");
    }
}

bool CandisBattery::IsOnBatteryPower() {
    candis_supply_state_t supply{};
    return candis_power_read_supply(&supply) == ESP_OK && Discharging(supply);
}

bool CandisBattery::GetLevel(int& level, bool& charging, bool& discharging) const {
    const Snapshot state = snapshot_.load();
    level = state.level;
    charging = state.charging;
    discharging = state.discharging;
    return state.valid;
}

void CandisBattery::TaskEntry(void* arg) {
    auto& battery = *static_cast<CandisBattery*>(arg);
    // The BSP owns the PMU and serialises every access behind its board lock, so the
    // supply and charge state is read through it. CandisBoard keeps the BSP bus alive
    // for the application lifetime; looking up its installed handle avoids running BSP
    // charge initialization on a poll.
    tg28_esp_t pmu{};
    bool logged_supply = false;
    bool logged_level = false;
    uint32_t last_console = 0;
    unsigned charge_attempts = 0;
    bool last_battery_power = false;
    for (;;) {
        if (!pmu.device) {
            i2c_master_bus_handle_t bus = nullptr;
            if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) == ESP_OK && bus) {
                const tg28_esp_config_t config = TG28_ESP_CONFIG_DEFAULT();
                tg28_esp_open(&pmu, bus, &config);
            }
        }

        candis_supply_state_t supply{};
        const bool supply_valid = candis_power_read_supply(&supply) == ESP_OK;
        const bool discharging = supply_valid && Discharging(supply);
        if (discharging != last_battery_power) {
            last_battery_power = discharging;
            battery.on_battery_power_changed_(discharging);
        }
        if (supply_valid) {
            // The BSP applies the board's 200 mA profile while it owns the bus at startup.
            // A battery attached later would otherwise stay on the 50 mA OTP setpoint, so the
            // profile is requested again whenever the supply allows it. Each call samples the
            // charger three times, so the attempts are bounded and restart with the supply.
            if (supply.vbus_good && supply.battery_present) {
                if (charge_attempts < CHARGE_PROFILE_ATTEMPTS) {
                    ++charge_attempts;
                    const esp_err_t err = candis_power_ensure_default_charge();
                    if (err == ESP_OK) {
                        charge_attempts = CHARGE_PROFILE_ATTEMPTS;
                        ESP_LOGI(kTag, "Default charge profile applied");
                    } else if (charge_attempts == CHARGE_PROFILE_ATTEMPTS) {
                        ESP_LOGW(kTag, "Default charge profile unavailable: %s",
                                 esp_err_to_name(err));
                    }
                }
            } else {
                charge_attempts = 0;
            }

            // A late-opening terminal gets a fresh snapshot on the next successful poll.
            const auto console = CandisUsbConsoleOpenCount();
            if (console != last_console) {
                logged_supply = logged_level = false;
                last_console = console;
            }
            // The BSP does not expose the fuel gauge, so the state of charge stays the
            // one direct register read on this board.
            uint8_t percent = 0;
            if (!supply.battery_present) {
                battery.snapshot_.store(Snapshot{});
                if (!logged_supply) {
                    ESP_LOGI(kTag, "VBUS=%d battery=0 SOC=unavailable", supply.vbus_good);
                    logged_supply = true;
                }
                logged_level = false;
            } else if (pmu.device && tg28_esp_read_soc(&pmu, &percent) == ESP_OK) {
                if (!logged_level) {
                    ESP_LOGI(kTag, "VBUS=%d battery=1 SOC=%u%% charging=%d discharging=%d",
                             supply.vbus_good, unsigned(percent), supply.battery_charging,
                             discharging);
                    logged_supply = logged_level = true;
                }
                battery.snapshot_.store({percent, supply.battery_charging, discharging, true});
            } else {
                battery.snapshot_.store({0, supply.battery_charging, discharging, false});
                if (!logged_supply) {
                    ESP_LOGI(kTag, "VBUS=%d battery=1 SOC=unavailable", supply.vbus_good);
                    logged_supply = true;
                }
                logged_level = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(BATTERY_POLL_INTERVAL_MS));
    }
}
