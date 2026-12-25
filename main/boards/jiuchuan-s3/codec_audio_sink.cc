#include "codec_audio_sink.h"

#include <esp_log.h>

namespace {
    constexpr const char* TAG = "CodecSink";

    // 约 1 秒喂功耗定时器
    constexpr size_t kNotifyIntervalBytes = 48000;
}  // namespace

CodecAudioSink::CodecAudioSink(AudioCodec* codec, ActiveHook on_active)
    : codec_(codec), output_(&AudioOutput::GetInstance()), on_active_(std::move(on_active)) 
{
    if (output_ != nullptr) output_->Initialize(codec_);
}

void CodecAudioSink::NotifyActive() {
    if (on_active_) on_active_();
}


esp_err_t CodecAudioSink::Open(const PcmFormat& fmt) 
{
    if (codec_ == nullptr || output_ == nullptr) return ESP_ERR_INVALID_STATE;

    // AudioCodec 的采样率是构造时定死的，格式对不上说明播放器没配 output_format，
    if (fmt.sample_rate != 0 && static_cast<int>(fmt.sample_rate) != codec_->output_sample_rate()) {
        ESP_LOGW(TAG, "播放器输出 %u Hz 与 codec 的 %d Hz 不一致，请在 Config::output_format 指定",
                 static_cast<unsigned>(fmt.sample_rate), codec_->output_sample_rate());
    }

    // 引用计数占用输出：播放会话期间功耗定时器不会把输出关掉
    output_->AcquireLocal();
    output_->SetLocalGain(1.0f);
    bytes_since_hook_ = 0;
    opened_           = true;
    NotifyActive();
    ESP_LOGI(TAG, "打开输出：%u Hz / %u bit / %u ch", static_cast<unsigned>(fmt.sample_rate),
             fmt.bits_per_sample, fmt.channels);
    return ESP_OK;
}

esp_err_t CodecAudioSink::Pause() 
{
    if (codec_ == nullptr || output_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    
    output_->SetLocalGain(0.0f);    // 先把自己这一路淡出
    output_->ReleaseLocal();        // ，再归还输出占用
    return ESP_OK;
}

esp_err_t CodecAudioSink::Resume() 
{
    if (codec_ == nullptr || output_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    output_->AcquireLocal();
    output_->SetLocalGain(1.0f);
    NotifyActive();
    return ESP_OK;
}

size_t CodecAudioSink::Write(const void* data, size_t len) 
{
    if (codec_ == nullptr || output_ == nullptr || data == nullptr || len == 0) {
        return 0;
    }

    // 空闲 15 秒后 AudioService 的功耗定时器会把输出关掉，复用层在 Write 内部会兜住，
    const size_t samples = len / sizeof(int16_t);
    output_->Write(static_cast<const int16_t*>(data), samples, AudioSource::kLocal);
    const size_t written = samples * sizeof(int16_t);

    bytes_since_hook_ += written;
    if (bytes_since_hook_ >= kNotifyIntervalBytes) {
        bytes_since_hook_ = 0;
        NotifyActive();
    }
    return written;
}

esp_err_t CodecAudioSink::Close() 
{
    if (codec_ == nullptr || output_ == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!opened_) {
        return ESP_OK;
    }
    opened_ = false;
    output_->ReleaseLocal();
    return ESP_OK;
}
