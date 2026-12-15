#include "mindbuddy_speaker_codec.h"

#include <esp_err.h>
#include <esp_log.h>

#include <cmath>

#define TAG "MindBuddySpeaker"

MindBuddySpeakerCodec::MindBuddySpeakerCodec(int input_sample_rate, int output_sample_rate,
                                             gpio_num_t spk_bclk, gpio_num_t spk_ws,
                                             gpio_num_t spk_dout, gpio_num_t mic_sck,
                                             gpio_num_t mic_ws, gpio_num_t mic_din)
    : NoAudioCodecSimplex(input_sample_rate, output_sample_rate, spk_bclk, spk_ws, spk_dout,
                          mic_sck, mic_ws, mic_din) {
    // Same Philips timing as the base (32-bit data/slot, ws_width 32, one-bit
    // delay, MSB first, little-endian); only the slots change to stereo/both.
    // The TX channel is initialized but not yet enabled, as reconfig requires.
    i2s_std_slot_config_t slot_cfg =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    ESP_ERROR_CHECK(i2s_channel_reconfig_std_slot(tx_handle_, &slot_cfg));
    // AudioCodec::Start() replaces this with the saved volume when there is one.
    output_volume_ = kDefaultVolume;
    ESP_LOGI(TAG, "Speaker: stereo, same sample in both slots");
}

// NoAudioCodec::Write() scaling, with each sample written to both slots.
int MindBuddySpeakerCodec::Write(const int16_t* data, int samples) {
    std::lock_guard<std::mutex> lock(data_if_mutex_);
    if (stereo_buffer_.size() < static_cast<size_t>(samples) * kSlots) {
        stereo_buffer_.resize(static_cast<size_t>(samples) * kSlots);
    }
    int32_t* buffer = stereo_buffer_.data();

    // output_volume_: 0-100, volume_factor: 0-65536
    int32_t volume_factor = pow(double(output_volume_) / 100.0, 2) * 65536;
    for (int i = 0; i < samples; i++) {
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

    const size_t frame_bytes = kSlots * sizeof(int32_t);
    size_t bytes_written;
    ESP_ERROR_CHECK(i2s_channel_write(tx_handle_, buffer, samples * frame_bytes, &bytes_written,
                                      portMAX_DELAY));
    return bytes_written / frame_bytes;
}
