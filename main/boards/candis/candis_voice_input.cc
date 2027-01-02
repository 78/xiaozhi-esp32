#include "candis_voice_input.h"

#include <esp_log.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

CandisVoiceInput::~CandisVoiceInput() {
#if CONFIG_CANDIS_MIC_WEBRTC_NS
    if (ns_) {
        ns_destroy(ns_);
    }
#endif
    if (resampler_) {
        esp_ae_rate_cvt_close(resampler_);
    }
}

bool CandisVoiceInput::Reset() {
    consumed_ = buffered_ = 0;
    if (resampler_) {
        if (esp_ae_rate_cvt_reset(resampler_) != ESP_AE_ERR_OK) {
            esp_ae_rate_cvt_close(resampler_);
            resampler_ = nullptr;
            buffer_.reset();
        }
    }
    if (!resampler_) {
        // Match XiaoZhi's 16-bit mono input rate converter settings.
        esp_ae_rate_cvt_cfg_t cfg = {
            .src_rate = kNativeRate,
            .dest_rate = kVoiceRate,
            .channel = 1,
            .bits_per_sample = 16,
            .complexity = 2,
            .perf_type = ESP_AE_RATE_CVT_PERF_TYPE_SPEED,
        };
        if (esp_ae_rate_cvt_open(&cfg, &resampler_) != ESP_AE_ERR_OK) {
            return false;
        }
        uint32_t max_output = 0;
        if (esp_ae_rate_cvt_get_max_out_sample_num(resampler_, kNativeSamples, &max_output) ==
                ESP_AE_ERR_OK &&
            max_output > 0) {
            // Allow for a partial 10 ms frame carried from the preceding block.
            capacity_ = max_output + kVoiceSamples - 1;
            buffer_.reset(new (std::nothrow) int16_t[capacity_]);
        } else {
            buffer_.reset();
        }
        if (!buffer_) {
            esp_ae_rate_cvt_close(resampler_);
            resampler_ = nullptr;
            return false;
        }
    }

    constexpr char kTag[] = "CandisVoiceInput";
#if CONFIG_CANDIS_MIC_WEBRTC_NS
    if (denoise_) {
        if (ns_) {
            ns_destroy(ns_);
        }
        // ESP-SR 2.4.7 uses WebRTC policy 2 for its single-microphone NS.
        ns_ = ns_pro_create(kBlockMs, 2, kVoiceRate);
        if (!ns_) {
            ESP_LOGW(kTag, "WebRTC NS unavailable, continuing with fused microphone audio");
        } else {
            ESP_LOGI(kTag, "Dual microphones at 48 kHz, WebRTC NS at 16 kHz");
        }
    }
#else
    if (denoise_) {
        ESP_LOGI(kTag, "Dual microphones at 48 kHz, 16 kHz voice output with WebRTC NS off");
    }
#endif
    return true;
}

bool CandisVoiceInput::Feed(int16_t (&native)[kNativeSamples]) {
    const uint32_t carry = buffered_ % kVoiceSamples;
    if (!resampler_ || consumed_ != buffered_ - carry) {
        return false;
    }
    if (carry && consumed_) {
        std::memmove(buffer_.get(), buffer_.get() + consumed_, carry * sizeof(int16_t));
    }
    uint32_t produced = capacity_ - carry;
    if (esp_ae_rate_cvt_process(resampler_, native, kNativeSamples, buffer_.get() + carry,
                                &produced) != ESP_AE_ERR_OK ||
        produced > capacity_ - carry) {
        return false;
    }
    consumed_ = 0;
    buffered_ = carry + produced;
#if CONFIG_CANDIS_MIC_WEBRTC_NS
    if (ns_ && denoise_enabled_) {
        for (uint32_t offset = 0; offset + kVoiceSamples <= buffered_; offset += kVoiceSamples) {
            int16_t* frame = buffer_.get() + offset;
            ns_process(ns_, frame, native);
            std::copy_n(native, kVoiceSamples, frame);
        }
    }
#endif
    // Report what the AFE is about to see, so a wake word that never fires can be told
    // apart from a capture chain that delivers silence.
    const uint32_t frames = buffered_ / kVoiceSamples;
    if (frames != 0) {
        const int16_t* frame = buffer_.get() + (frames - 1) * kVoiceSamples;
        double energy = 0.0;
        for (int i = 0; i < kVoiceSamples; ++i) {
            energy += static_cast<double>(frame[i]) * frame[i];
        }
        last_frame_rms_ = static_cast<float>(std::sqrt(energy / kVoiceSamples));
    }
    return true;
}

size_t CandisVoiceInput::Read(int16_t* dest, size_t count) {
    const uint32_t ready = buffered_ - buffered_ % kVoiceSamples;
    const size_t n = std::min<size_t>(count, ready - consumed_);
    if (n) {
        std::copy_n(buffer_.get() + consumed_, n, dest);
        consumed_ += n;
    }
    return n;
}
