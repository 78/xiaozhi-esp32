#include "candis_microphones.h"

#include <algorithm>
#include <cmath>
#include <cstring>

void CandisMicrophones::Reset(StereoBlock& input) {
    *this = {};
    std::fill_n(input, kPrefix * 2, 0);
}

void CandisMicrophones::Steer(const int16_t* pcm, int left_mean, int right_mean) {
    constexpr int n = kFrames - 2 * kMaxLag;
    const int16_t* left = pcm + 2 * kMaxLag;
    int64_t left_energy = 0;
    for (int i = 0; i < n; ++i) {
        const int32_t l = left[2 * i] - left_mean;
        left_energy += int64_t(l) * l;
    }
    const float gate = floor_ * floor_ * n * 4;
    if (left_energy <= gate) {
        votes_ = 0;
        return;
    }
    float peak[2]{};
    int peak_lag[2]{};
    for (int candidate = -kMaxLag; candidate <= kMaxLag; ++candidate) {
        const int16_t* right = left + 2 * candidate + 1;
        int64_t cross = 0, right_energy = 0;
        for (int i = 0; i < n; ++i) {
            const int32_t l = left[2 * i] - left_mean;
            const int32_t r = right[2 * i] - right_mean;
            cross += int64_t(l) * r;
            right_energy += int64_t(r) * r;
        }
        if (right_energy <= gate)
            continue;
        const int inverted = cross < 0;
        const float score = std::abs(float(cross)) / std::sqrt(float(left_energy) * right_energy);
        if (score > peak[inverted]) {
            peak[inverted] = score;
            peak_lag[inverted] = candidate;
        }
    }
    const int winner = peak[1] > peak[0];
    // A narrow-band tone can give equally strong opposite polarities a half-period apart.
    if (peak[winner] < 0.65f || peak[winner] - peak[1 - winner] < 0.10f) {
        votes_ = 0;
        return;
    }
    const int sign = winner ? -1 : 1;
    if (sign != polarity_) {
        votes_ = votes_ * sign > 0 ? votes_ + sign : sign;
        if (std::abs(votes_) < 3)
            return;
        polarity_ = sign;
        lag_ = peak_lag[winner];
    } else {
        lag_ += std::clamp(peak_lag[winner] - lag_, -1, 1);
    }
    votes_ = 0;
}

void CandisMicrophones::Mix(StereoBlock& input, int16_t (&out)[kFrames], bool playing,
                            int selection, float target_floor, float gain_cap) {
    const int16_t* pcm = input + 2 * kPrefix;
    int64_t sum[2]{}, energy = 0;
    for (int i = 0; i < kFrames; ++i) {
        for (int ch = 0; ch < 2; ++ch) {
            const int32_t s = pcm[2 * i + ch];
            sum[ch] += s;
            energy += s * s;
        }
    }
    energy -= (sum[0] * sum[0] + sum[1] * sum[1]) / kFrames;
    const float level = std::sqrt(float(energy) / (2 * kFrames));
    if (!playing) {
        if (level < floor_)
            floor_ += .2f * (level - floor_);
        else if (level < 2 * floor_)
            floor_ += .002f * (level - floor_);
        floor_ = std::max(40.0f, floor_);
        if (selection == 0)
            Steer(pcm, sum[0] / kFrames, sum[1] / kFrames);
    }
    const float wanted = std::clamp(target_floor / floor_, 1.0f, gain_cap);
    gain_ += .05f * (wanted - gain_);
    // On this board the 12x pre-AEC path clipped several percent of a playback
    // fixture. Keep the linear echo and near speech within the input range of AEC.
    applied_gain_ = playing ? std::min(gain_, 2.0f) : gain_;
    const bool combine = selection == 0 && polarity_ != 0 && votes_ == 0 && !playing;
    const int16_t* left = pcm - 2 * kMaxLag;
    const int16_t* right = left + 2 * lag_ + 1;
    int64_t mixed_sum = 0, mixed_energy = 0;
    for (int i = 0; i < kFrames; ++i) {
        int mixed = pcm[2 * i + (selection == 2 ? 1 : 0)];
        if (combine)
            mixed = (int(left[2 * i]) + polarity_ * int(right[2 * i])) / 2;
        mixed_sum += mixed;
        mixed_energy += int64_t(mixed) * mixed;
        out[i] = std::clamp(int(mixed * applied_gain_), -32000, 32000);
    }
    rms_ = std::sqrt(float(mixed_energy - mixed_sum * mixed_sum / kFrames) / kFrames);
    std::memmove(input, input + kFrames * 2, kPrefix * 2 * sizeof(int16_t));
}
