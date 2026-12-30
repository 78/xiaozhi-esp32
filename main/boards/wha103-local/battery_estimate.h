#pragma once

#include <array>

// Approximate stock WHA103 table, recovered by Push-to-AI from the vendor image.
// ADC1 channel 2 / GPIO2, 12-bit, 12 dB attenuation. Not a calibrated fuel gauge.
inline int Wha103BatteryPercentFromAdc(int raw) {
    constexpr int adc[] = {2450, 2556, 2662, 2768, 2874, 3080};
    constexpr int percent[] = {0, 20, 40, 60, 80, 100};
    if (raw <= adc[0]) {
        return 0;
    }
    for (int i = 1; i < 6; ++i) {
        if (raw <= adc[i]) {
            return percent[i - 1] +
                   (raw - adc[i - 1]) * (percent[i] - percent[i - 1]) / (adc[i] - adc[i - 1]);
        }
    }
    return 100;
}

class Wha103BatteryEstimate {
public:
    void AddReading(int raw) {
        // Rail readings do not establish that a battery is connected.
        if (raw <= 0 || raw >= 4095) {
            Invalidate();
            return;
        }
        readings_[next_] = raw;
        next_ = (next_ + 1) % readings_.size();
        if (count_ < static_cast<int>(readings_.size())) {
            ++count_;
        }
        if (count_ < static_cast<int>(readings_.size())) {
            return;
        }
        raw_ = (readings_[0] + readings_[1] + readings_[2]) / 3;
        level_ = Wha103BatteryPercentFromAdc(raw_);
        if (level_ >= 80) {
            keep_awake_ = true;
        } else if (level_ <= 60) {
            keep_awake_ = false;
        }
    }

    void Invalidate() {
        count_ = 0;
        next_ = 0;
        raw_ = -1;
        level_ = -1;
        keep_awake_ = false;
    }

    int level() const { return level_; }
    int raw() const { return raw_; }
    bool keep_awake() const { return keep_awake_; }

private:
    std::array<int, 3> readings_ = {};
    unsigned next_ = 0;
    int count_ = 0;
    int raw_ = -1;
    int level_ = -1;
    bool keep_awake_ = false;
};
