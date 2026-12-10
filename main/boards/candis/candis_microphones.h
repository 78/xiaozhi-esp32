#pragma once

#include <cstdint>

// One RX task owns the microphone state. The prefix in the DMA staging buffer
// supplies real samples at block boundaries for either direction of steering.
class CandisMicrophones {
public:
    static constexpr int kFrames = 480;
    static constexpr int kMaxLag = 4;  // 24 mm at 48 kHz
    static constexpr int kPrefix = 2 * kMaxLag;
    using StereoBlock = int16_t[(kFrames + kPrefix) * 2];
    void Reset(StereoBlock& input);
    void Mix(StereoBlock& input, int16_t (&out)[kFrames], bool playing, int selection,
             float target_floor, float gain_cap);
    int lag() const { return lag_; }
    float gain() const { return applied_gain_; }
    float floor() const { return floor_; }
    float rms() const { return rms_; }

private:
    void Steer(const int16_t* pcm, int left_mean, int right_mean);
    int polarity_ = 0;
    int votes_ = 0;
    int lag_ = 0;
    float floor_ = 200.0f;
    float gain_ = 1.0f;
    float applied_gain_ = 1.0f;
    float rms_ = 0;
};
