#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include <esp_ae_rate_cvt.h>
#include <sdkconfig.h>
#if CONFIG_CANDIS_MIC_WEBRTC_NS
#include <esp_ns.h>
#endif

// One native 10 ms block at a time, after microphone alignment and mixing.
// Only the codec's input task processes or resets this stream.
class CandisVoiceInput {
public:
    static constexpr int kNativeRate = 48000;
    static constexpr int kVoiceRate = 16000;
    static constexpr int kBlockMs = 10;
    static constexpr int kNativeSamples = kNativeRate * kBlockMs / 1000;
    static constexpr int kVoiceSamples = kVoiceRate * kBlockMs / 1000;

    // The microphone path denoises. A playback reference must not: the AFE's echo canceller
    // needs it exactly as it was sent to the DAC.
    explicit CandisVoiceInput(bool denoise = true) : denoise_(denoise) {}

    ~CandisVoiceInput();
    bool Reset();
    // Drain available voice samples before feeding the next native block.
    // The native block is also scratch space after the converter consumes it.
    bool Feed(int16_t (&native)[kNativeSamples]);
    size_t Read(int16_t* dest, size_t count);
    // RMS of the most recently produced 10 ms voice frame, for level diagnostics.
    float last_frame_rms() const { return last_frame_rms_; }
    // Suppression is skipped while the device plays, so the echo canceller sees the echo
    // instead of whatever the suppressor left of it.
    void SetDenoise(bool denoise) { denoise_enabled_ = denoise; }

private:
    bool denoise_;
    bool denoise_enabled_ = true;
    esp_ae_rate_cvt_handle_t resampler_ = nullptr;
#if CONFIG_CANDIS_MIC_WEBRTC_NS
    ns_handle_t ns_ = nullptr;
#endif
    std::unique_ptr<int16_t[]> buffer_;
    uint32_t capacity_ = 0;
    uint32_t buffered_ = 0;
    uint32_t consumed_ = 0;
    float last_frame_rms_ = 0.0f;
};
