#ifndef PCM_LEVEL_METER_H
#define PCM_LEVEL_METER_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>

// Accumulates level statistics of 16-bit PCM for periodic diagnostics. Add()
// and Take() may run on different tasks; a short lock keeps each interval
// consistent. No allocation, no logging.
class PcmLevelMeter {
public:
    struct Snapshot {
        uint32_t samples = 0;
        uint32_t rms = 0;         // total RMS (includes DC)
        uint32_t peak = 0;        // largest absolute sample
        int32_t dc = 0;           // average signed sample value (DC offset)
        uint32_t ac_rms = 0;      // RMS with the DC offset removed
        int32_t min = 0;          // smallest sample (0 when no samples)
        int32_t max = 0;          // largest sample (0 when no samples)
        uint32_t dc_percent = 0;  // share of signal power that is DC, 0..100
    };

    // Measures one channel: every `stride`-th sample starting at data[0].
    void Add(const int16_t* data, size_t count, size_t stride) {
        if (data == nullptr || stride == 0) {
            return;
        }
        int64_t sum = 0;
        uint64_t sum_squares = 0;
        uint32_t peak = 0;
        int32_t min = INT32_MAX;
        int32_t max = INT32_MIN;
        uint32_t samples = 0;
        for (size_t i = 0; i < count; i += stride) {
            const int32_t v = data[i];
            const uint32_t a = static_cast<uint32_t>(v < 0 ? -v : v);
            sum += v;
            sum_squares += static_cast<uint64_t>(a) * a;
            if (a > peak) {
                peak = a;
            }
            if (v < min) {
                min = v;
            }
            if (v > max) {
                max = v;
            }
            ++samples;
        }
        if (samples == 0) {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        sum_ += sum;
        sum_squares_ += sum_squares;
        samples_ += samples;
        if (peak > peak_) {
            peak_ = peak;
        }
        if (min < min_) {
            min_ = min;
        }
        if (max > max_) {
            max_ = max;
        }
    }

    // Returns the statistics since the previous call and starts a new interval.
    Snapshot Take() {
        int64_t sum;
        uint64_t sum_squares;
        Snapshot snapshot;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            sum = sum_;
            sum_squares = sum_squares_;
            snapshot.samples = samples_;
            snapshot.peak = peak_;
            if (samples_ > 0) {
                snapshot.min = min_;
                snapshot.max = max_;
            }
            sum_ = 0;
            sum_squares_ = 0;
            samples_ = 0;
            peak_ = 0;
            min_ = INT32_MAX;
            max_ = INT32_MIN;
        }
        if (snapshot.samples == 0) {
            return snapshot;  // nothing measured: all levels stay zero
        }
        const double n = static_cast<double>(snapshot.samples);
        const double mean = static_cast<double>(sum) / n;
        const double mean_square = static_cast<double>(sum_squares) / n;
        // Variance = E[x^2] - E[x]^2; rounding can make it slightly negative
        // for a pure offset, so clamp it at zero before the square root.
        double variance = mean_square - mean * mean;
        if (variance < 0.0) {
            variance = 0.0;
        }
        snapshot.rms = static_cast<uint32_t>(std::sqrt(mean_square) + 0.5);
        snapshot.dc = static_cast<int32_t>(std::lround(mean));
        snapshot.ac_rms = static_cast<uint32_t>(std::sqrt(variance) + 0.5);
        if (mean_square > 0.0) {
            double share = mean * mean / mean_square * 100.0;
            share = share < 0.0 ? 0.0 : (share > 100.0 ? 100.0 : share);
            snapshot.dc_percent = static_cast<uint32_t>(share + 0.5);
        }
        return snapshot;
    }

private:
    std::mutex mutex_;
    int64_t sum_ = 0;
    uint64_t sum_squares_ = 0;
    uint32_t samples_ = 0;
    uint32_t peak_ = 0;
    int32_t min_ = INT32_MAX;
    int32_t max_ = INT32_MIN;
};

#endif  // PCM_LEVEL_METER_H
