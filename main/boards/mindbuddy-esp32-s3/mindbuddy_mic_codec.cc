#include "mindbuddy_mic_codec.h"

#include <esp_log.h>
#include <esp_timer.h>

#include <cmath>

#define TAG "MindBuddyMic"

namespace {

// Level of an RMS value relative to a full-scale value, in whole dB (-99 = silence).
int LevelDb(uint32_t rms, double full_scale) {
    return rms == 0 ? -99 : static_cast<int>(std::lround(20.0 * std::log10(rms / full_scale)));
}

}  // namespace

// Same acquisition and conversion as NoAudioCodec::Read(); only the statistics
// are added. The buffer is reused instead of allocated on every call.
int MindBuddyMicCodec::Read(int16_t* dest, int samples) {
    size_t bytes_read;
    constexpr uint32_t kReadTimeoutMs = 200;

    if (bit32_buffer.size() < static_cast<size_t>(samples)) {
        bit32_buffer.resize(samples);
    }
    // clang-format off
    // Kept character-for-character identical to NoAudioCodec::Read().
    if (i2s_channel_read(rx_handle_, bit32_buffer.data(), samples * sizeof(int32_t), &bytes_read, kReadTimeoutMs) != ESP_OK) {
        return 0;
    }

    samples = bytes_read / sizeof(int32_t);
    for (int i = 0; i < samples; i++) {
        int32_t value = bit32_buffer[i] >> 12;
        dest[i] = (value > INT16_MAX) ? INT16_MAX : (value < -INT16_MAX) ? -INT16_MAX : (int16_t)value;
        stats_.Add(bit32_buffer[i], dest[i]);
    }
    // clang-format on

    const int64_t now = esp_timer_get_time();
    if (last_report_us_ == 0) {
        last_report_us_ = now;
    } else if (now - last_report_us_ >= kReportIntervalUs ||
               stats_.samples() >= Pcm32Stats::kMaxSamples) {
        Report(now);
    }
    return samples;
}

void MindBuddyMicCodec::Report(int64_t now) {
    const int64_t elapsed = now - last_report_us_;
    last_report_us_ = now;
    const Pcm32Stats::Snapshot s = stats_.Take();
    // pre24 is relative to 24-bit full scale (2^23), post to 16-bit (32768).
    ESP_LOGI(TAG,
             "PCM32 diag %ldms: n=%lu raw32 min=%ld max=%ld | pre24 rms=%lu (%d dBFS24) | "
             "post rms=%lu (%d dBFS) | clipped=%lu lowbyte_nonzero=%lu",
             static_cast<long>(elapsed / 1000), static_cast<unsigned long>(s.samples),
             static_cast<long>(s.raw_min), static_cast<long>(s.raw_max),
             static_cast<unsigned long>(s.pre24_rms), LevelDb(s.pre24_rms, 8388608.0),
             static_cast<unsigned long>(s.post_rms), LevelDb(s.post_rms, 32768.0),
             static_cast<unsigned long>(s.clipped), static_cast<unsigned long>(s.lowbyte_nonzero));
}
