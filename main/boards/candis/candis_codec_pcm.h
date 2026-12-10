#pragma once

#include <bsp/candis_audio.h>
#include <cstddef>
#include <cstdint>

// The BSP owns the duplex session and its power rails. Each LRCK period carries
// two 32-bit words. The ES8389 puts an ADC sample above its DAC copy in each word.
class CandisCodecPcm {
public:
    static constexpr size_t kReadFrames = 480;
    esp_err_t Open();
    esp_err_t Close();
    esp_err_t Read(int16_t* microphones, int16_t* reference, size_t frames, size_t* received,
                   uint32_t timeout_ms);
    esp_err_t Write(const int16_t* mono, size_t frames, unsigned percent, size_t* sent,
                    uint32_t timeout_ms);

private:
    bool owns_session_ = false;
    // The input and output tasks may use the BSP concurrently.
    alignas(16) int16_t rx_[4 * kReadFrames];
    alignas(16) int16_t tx_[4 * CANDIS_AUDIO_PLAYBACK_BLOCK_FRAMES];
};
