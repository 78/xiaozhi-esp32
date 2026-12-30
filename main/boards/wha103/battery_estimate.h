#pragma once

#include <array>

// Approximate 1S Li-Ion/Li-Po battery percentage from calibrated battery voltage (mV)
// under light MCU/Wi-Fi load. Not a calibrated coulomb-counter fuel gauge.
inline int Wha103BatteryPercentFromMillivolts(int vbat_mv) {
    constexpr int mv[] = {3350, 3550, 3680, 3760, 3850, 3990, 4160};
    constexpr int percent[] = {0, 10, 20, 40, 60, 80, 100};
    if (vbat_mv <= mv[0]) {
        return 0;
    }
    constexpr int count = static_cast<int>(sizeof(mv) / sizeof(mv[0]));
    for (int i = 1; i < count; ++i) {
        if (vbat_mv <= mv[i]) {
            return percent[i - 1] +
                   (vbat_mv - mv[i - 1]) * (percent[i] - percent[i - 1]) / (mv[i] - mv[i - 1]);
        }
    }
    return 100;
}

class Wha103BatteryEstimate {
public:
    void AddReading(int vbat_mv) {
        // Implausible or rail readings do not establish that a battery is connected.
        if (vbat_mv < 2500 || vbat_mv > 5000) {
            Invalidate();
            return;
        }
        readings_[next_] = vbat_mv;
        next_ = (next_ + 1) % readings_.size();
        if (count_ < static_cast<int>(readings_.size())) {
            ++count_;
        }
        if (count_ < static_cast<int>(readings_.size())) {
            return;
        }
        vbat_mv_ = (readings_[0] + readings_[1] + readings_[2]) / 3;
        level_ = Wha103BatteryPercentFromMillivolts(vbat_mv_);
        if (level_ >= 80) {
            keep_awake_ = true;
        } else if (level_ <= 60) {
            keep_awake_ = false;
        }
    }

    void Invalidate() {
        count_ = 0;
        next_ = 0;
        vbat_mv_ = -1;
        level_ = -1;
        keep_awake_ = false;
    }

    int level() const { return level_; }
    int millivolts() const { return vbat_mv_; }
    bool keep_awake() const { return keep_awake_; }

private:
    std::array<int, 3> readings_ = {};
    unsigned next_ = 0;
    int count_ = 0;
    int vbat_mv_ = -1;
    int level_ = -1;
    bool keep_awake_ = false;
};
