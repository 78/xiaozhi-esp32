#ifndef MINDBUDDY_SPEAKER_CODEC_H
#define MINDBUDDY_SPEAKER_CODEC_H

#include "codecs/no_audio_codec.h"

#include <cstdint>
#include <vector>

// Production MindBuddy codec: NoAudioCodecSimplex (INMP441 RX and I2S TX setup
// unchanged) with the speaker output that was verified on the MAX98357A:
// stereo frames with the same sample in both the left and right slot, at the
// same 24 kHz, 32-bit Philips timing. The base class sends mono in the left
// slot only (the right slot is silent on the ESP32-S3).
class MindBuddySpeakerCodec : public NoAudioCodecSimplex {
public:
    MindBuddySpeakerCodec(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk,
                          gpio_num_t spk_ws, gpio_num_t spk_dout, gpio_num_t mic_sck,
                          gpio_num_t mic_ws, gpio_num_t mic_din);

    // Volume used only when no volume has been saved yet. Speech was clear at
    // 20-25 and distorted from about 30 on the current 5 V supply.
    static constexpr int kDefaultVolume = 25;

protected:
    int Write(const int16_t* data, int samples) override;

private:
    static constexpr int kSlots = 2;      // left + right, same sample
    std::vector<int32_t> stereo_buffer_;  // grow-only; guarded by data_if_mutex_
};

#endif  // MINDBUDDY_SPEAKER_CODEC_H
