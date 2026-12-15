#include "mindbuddy_speaker_test_codec.h"

#include <esp_err.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cmath>
#include <cstdlib>
#include <vector>

#define TAG "SpeakerTest"

MindBuddySpeakerTestCodec::MindBuddySpeakerTestCodec(int input_sample_rate, int output_sample_rate,
                                                     gpio_num_t spk_bclk, gpio_num_t spk_ws,
                                                     gpio_num_t spk_dout, gpio_num_t mic_sck,
                                                     gpio_num_t mic_ws, gpio_num_t mic_din)
    : NoAudioCodecSimplex(input_sample_rate, output_sample_rate, spk_bclk, spk_ws, spk_dout,
                          mic_sck, mic_ws, mic_din) {
    // Same Philips timing as the base (32-bit data/slot, ws_width 32, one-bit
    // delay, MSB first, little-endian); only the slots change to both, stereo.
    // The TX channel is initialized but not yet enabled, as reconfig requires.
    i2s_std_slot_config_t slot_cfg =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    const esp_err_t err = i2s_channel_reconfig_std_slot(tx_handle_, &slot_cfg);
    ESP_LOGI(TAG, "TX slot reconfig to stereo, both slots: %s", esp_err_to_name(err));
    ESP_ERROR_CHECK(err);
}

void MindBuddySpeakerTestCodec::Start() {
    NoAudioCodecSimplex::Start();
    ESP_LOGI(TAG, "Playback volume %d -> %d (test image, not saved)", output_volume_,
             kPlaybackVolume);
    output_volume_ = kPlaybackVolume;
    ESP_LOGI(
        TAG,
        "TX: I2S port 0, BCLK=15 LRC=16 DIN=7, %d Hz, 32-bit Philips, stereo: sample in L and R",
        output_sample_rate());
    if (xTaskCreate(DiagnosticTask, "spk_test", 4096, this, 2, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "Could not start the speaker test task");
    }
}

// NoAudioCodec::Write() scaling, with each sample written to both slots
// (L, R, L, R, ...) plus counters; an I2S error is logged, not fatal.
int MindBuddySpeakerTestCodec::Write(const int16_t* data, int samples) {
    std::lock_guard<std::mutex> lock(data_if_mutex_);
    if (stereo_buffer_.size() < static_cast<size_t>(samples) * kSlots) {
        stereo_buffer_.resize(static_cast<size_t>(samples) * kSlots);
    }
    int32_t* buffer = stereo_buffer_.data();

    int32_t volume_factor = pow(double(output_volume_) / 100.0, 2) * 65536;
    uint32_t peak = 0;
    for (int i = 0; i < samples; i++) {
        const uint32_t magnitude = std::abs(static_cast<int32_t>(data[i]));
        if (magnitude > peak) {
            peak = magnitude;
        }
        int64_t temp = int64_t(data[i]) * volume_factor;
        int32_t value;
        if (temp > INT32_MAX) {
            value = INT32_MAX;
        } else if (temp < INT32_MIN) {
            value = INT32_MIN;
        } else {
            value = static_cast<int32_t>(temp);
        }
        buffer[i * kSlots] = value;      // left
        buffer[i * kSlots + 1] = value;  // right
    }

    uint32_t mismatches = 0;
    for (int i = 0; i < samples; i++) {
        if (buffer[i * kSlots] != buffer[i * kSlots + 1]) {
            mismatches++;
        }
    }
    if (samples > 0) {
        last_left_.store(buffer[(samples - 1) * kSlots]);
        last_right_.store(buffer[(samples - 1) * kSlots + 1]);
    }
    duplicate_mismatches_.fetch_add(mismatches);

    const size_t frame_bytes = kSlots * sizeof(int32_t);
    size_t bytes_written = 0;
    const esp_err_t err =
        i2s_channel_write(tx_handle_, buffer, samples * frame_bytes, &bytes_written, portMAX_DELAY);
    write_calls_.fetch_add(1);
    samples_requested_.fetch_add(samples);
    bytes_written_.fetch_add(bytes_written);
    if (err != ESP_OK) {
        write_errors_.fetch_add(1);
        last_error_.store(err);
    } else if (bytes_written != samples * frame_bytes) {
        short_writes_.fetch_add(1);
    }
    uint32_t previous = input_peak_.load();
    while (peak > previous && !input_peak_.compare_exchange_weak(previous, peak)) {
    }
    return bytes_written / frame_bytes;
}

void MindBuddySpeakerTestCodec::DiagnosticTask(void* arg) {
    auto* codec = static_cast<MindBuddySpeakerTestCodec*>(arg);
    vTaskDelay(pdMS_TO_TICKS(kStartDelayMs));
    codec->PlayTone();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(kReportIntervalMs));
        if (codec->write_calls_.load() > 0) {
            codec->ReportWrites("playback");
        }
    }
}

void MindBuddySpeakerTestCodec::PlayTone() {
    const int rate = output_sample_rate();
    const int chunk = rate * kChunkMs / 1000;
    const int chunks = kToneMs / kChunkMs;
    std::vector<int16_t> pcm(chunk);

    const bool was_enabled = output_enabled();
    if (!was_enabled) {
        EnableOutput(true);
    }
    const int saved_volume = output_volume_;
    output_volume_ = kToneVolume;  // not saved to NVS
    ESP_LOGI(TAG, "Tone start: %d Hz, %d ms, %d samples/chunk, amplitude %d, volume %d", kToneHz,
             kToneMs, chunk, kToneAmplitude, kToneVolume);

    ReportWrites(nullptr);  // clear counters
    const double step = 2.0 * M_PI * kToneHz / rate;
    const int ramp = rate / 200;  // 5 ms fade in/out
    const int total = chunk * chunks;
    for (int c = 0; c < chunks; c++) {
        for (int i = 0; i < chunk; i++) {
            const int n = c * chunk + i;
            double gain = 1.0;
            if (n < ramp) {
                gain = double(n) / ramp;
            } else if (n >= total - ramp) {
                gain = double(total - 1 - n) / ramp;
            }
            pcm[i] = static_cast<int16_t>(std::lround(kToneAmplitude * gain * std::sin(step * n)));
        }
        OutputData(pcm);  // same entry point AudioService uses for TTS
    }
    ReportWrites("tone");

    output_volume_ = saved_volume;
    if (!was_enabled && output_enabled()) {
        EnableOutput(false);
    }
    ESP_LOGI(TAG, "Tone done; volume restored to %d", saved_volume);
}

void MindBuddySpeakerTestCodec::ReportWrites(const char* label) {
    const uint32_t calls = write_calls_.exchange(0);
    const uint32_t samples = samples_requested_.exchange(0);
    const uint32_t bytes = bytes_written_.exchange(0);
    const uint32_t short_writes = short_writes_.exchange(0);
    const uint32_t errors = write_errors_.exchange(0);
    const int32_t last_error = last_error_.exchange(0);
    const uint32_t peak = input_peak_.exchange(0);
    const uint32_t mismatches = duplicate_mismatches_.exchange(0);
    if (label == nullptr) {
        return;
    }
    ESP_LOGI(TAG,
             "%s: writes=%lu samples=%lu bytes=%lu (expected %lu) short=%lu errors=%lu "
             "last_err=%s peak=%lu volume=%d enabled=%d | last L=%ld R=%ld dup_mismatch=%lu",
             label, (unsigned long)calls, (unsigned long)samples, (unsigned long)bytes,
             (unsigned long)(samples * kSlots * sizeof(int32_t)), (unsigned long)short_writes,
             (unsigned long)errors, errors ? esp_err_to_name(last_error) : "none",
             (unsigned long)peak, output_volume_, output_enabled() ? 1 : 0, (long)last_left_.load(),
             (long)last_right_.load(), (unsigned long)mismatches);
}
