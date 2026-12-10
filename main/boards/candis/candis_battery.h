#ifndef CANDIS_BATTERY_H
#define CANDIS_BATTERY_H

#include <atomic>
#include <cstdint>
#include <functional>

class CandisBattery {
public:
    void Start(std::function<void(bool)> on_battery_power_changed);
    static bool IsOnBatteryPower();
    bool GetLevel(int& level, bool& charging, bool& discharging) const;

private:
    // GetBatteryLevel can run concurrently with the board-lifetime polling task.
    struct Snapshot {
        uint8_t level;
        bool charging;
        bool discharging;
        bool valid;
    };

    static void TaskEntry(void* arg);
    std::atomic<Snapshot> snapshot_{Snapshot{}};
    std::atomic<bool> started_{false};
    std::function<void(bool)> on_battery_power_changed_;
};

#endif  // CANDIS_BATTERY_H
