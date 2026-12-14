#ifndef MINDBUDDY_PCM32_STATS_H
#define MINDBUDDY_PCM32_STATS_H

// Plain C++ (no ESP-IDF headers) so it can be unit-tested on a host.

#include <cmath>
#include <cstdint>

// Statistics of the INMP441 32-bit I2S words before and after the codec's
// ">> 12" conversion. Single-task use (the audio input task); no locking,
// no allocation, no logging.
class Pcm32Stats {
public:
    // Upper bound per interval that keeps the 64-bit sums safe:
    // 100000 * (2^23)^2 = 7.0e18 < 2^64.
    static constexpr uint32_t kMaxSamples = 100000;

    struct Snapshot {
        uint32_t samples = 0;
        int32_t raw_min = 0;  // raw 32-bit word (0 when no samples)
        int32_t raw_max = 0;
        uint32_t pre24_rms = 0;        // RMS of the signed 24-bit value (raw >> 8)
        uint32_t post_rms = 0;         // RMS of the converted 16-bit sample
        uint32_t clipped = 0;          // samples whose raw >> 12 left the int16 range
        uint32_t lowbyte_nonzero = 0;  // samples with bits 7..0 set (unused bits)
    };

    void Add(int32_t raw, int16_t converted) {
        const int64_t s24 = raw >> 8;  // INMP441 data is left-aligned in the slot
        pre24_squares_ += static_cast<uint64_t>(s24 * s24);
        const int64_t post = converted;
        post_squares_ += static_cast<uint64_t>(post * post);
        const int32_t shifted = raw >> 12;
        if (shifted > INT16_MAX || shifted < -INT16_MAX) {
            ++clipped_;
        }
        if ((raw & 0xFF) != 0) {
            ++lowbyte_nonzero_;
        }
        if (samples_ == 0 || raw < raw_min_) {
            raw_min_ = raw;
        }
        if (samples_ == 0 || raw > raw_max_) {
            raw_max_ = raw;
        }
        ++samples_;
    }

    uint32_t samples() const { return samples_; }

    // Returns the statistics since the previous call and starts a new interval.
    Snapshot Take() {
        Snapshot s;
        s.samples = samples_;
        if (samples_ > 0) {
            const double n = static_cast<double>(samples_);
            s.raw_min = raw_min_;
            s.raw_max = raw_max_;
            s.pre24_rms =
                static_cast<uint32_t>(std::sqrt(static_cast<double>(pre24_squares_) / n) + 0.5);
            s.post_rms =
                static_cast<uint32_t>(std::sqrt(static_cast<double>(post_squares_) / n) + 0.5);
            s.clipped = clipped_;
            s.lowbyte_nonzero = lowbyte_nonzero_;
        }
        samples_ = 0;
        raw_min_ = 0;
        raw_max_ = 0;
        pre24_squares_ = 0;
        post_squares_ = 0;
        clipped_ = 0;
        lowbyte_nonzero_ = 0;
        return s;
    }

private:
    uint32_t samples_ = 0;
    int32_t raw_min_ = 0;
    int32_t raw_max_ = 0;
    uint64_t pre24_squares_ = 0;
    uint64_t post_squares_ = 0;
    uint32_t clipped_ = 0;
    uint32_t lowbyte_nonzero_ = 0;
};

#endif  // MINDBUDDY_PCM32_STATS_H
