#include "audio_output.h"

#include <algorithm>
#include <cmath>

#include <esp_log.h>
#include <esp_timer.h>

namespace {
    constexpr const char* TAG = "AudioOutput";
    // TTS 的"活跃窗口"：收到数据后的这个窗口仍判定为发声
    constexpr int64_t kTtsActiveWindowUs = 300 * 1000;
}

AudioOutput& AudioOutput::GetInstance() {
    static AudioOutput instance;
    return instance;
}

/// @brief 绑定输出设备 codec
void AudioOutput::Initialize(AudioCodec* codec) 
{
    if (codec == nullptr) {
        ESP_LOGE(TAG, "codec 为空，输出设备复用层初始化失败");
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (codec_ == codec) {
        return;
    }
    codec_ = codec;
    ESP_LOGI(TAG, "已绑定 codec：输出 %d Hz / %d ch", codec_->output_sample_rate(),
             codec_->output_channels());
}

/// @brief 在指定时间窗口内是否有 TTS 数据
/// @note TTS 到达时刻不固定，不能用引用
bool AudioOutput::TtsActive() const {
    const int64_t last = last_tts_us_.load();
    if (last == 0) return false;

    return (esp_timer_get_time() - last) < kTtsActiveWindowUs;
}

/// @brief 确保输出打开/关闭
/// @note 为 TTS 侧兜底
void AudioOutput::SetOutputEnabled(bool enable) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (codec_ == nullptr) return;
    if (enable == codec_->output_enabled()) return;

    if (!enable) {
        TryCloseOutputUnlock();
        return;
    }
    codec_->EnableOutput(true);
    applied_gain_ = local_gain_.load();  // 重新打开时从当前目标开始，避免残留斜坡
}

/// @brief 本地申请使用输出设备
void AudioOutput::AcquireLocal() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (codec_ == nullptr) return;

   local_refs_ ++;
    if (!codec_->output_enabled()) {
        codec_->EnableOutput(true);
        applied_gain_ = local_gain_.load();
    }
}

/// @brief 本地释放输出设备
void AudioOutput::ReleaseLocal() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (local_refs_ > 0) local_refs_--;
    TryCloseOutputUnlock();
}

/// @brief 本地是否在使用输出设备
bool AudioOutput::LocalActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return local_refs_ > 0;
}

/// @brief 设置本地音源增益增益
/// @note 0.0 ~ 1.0
void AudioOutput::SetLocalGain(float start_gain) {
    auto clamped = std::clamp(start_gain, 0.0f, 1.0f);
    local_gain_.store(clamped);
}

/// @brief 尝试关闭输出设备
void AudioOutput::TryCloseOutputUnlock() {
    if (codec_ == nullptr) return;

    // 其他占用 or 将要占用判断
    if (local_refs_ > 0 || TtsActive()) return;

    if (codec_->output_enabled()) {
        codec_->EnableOutput(false);
    }
}

/// @brief 写入数据接口
/// @note 本地音源增益变化时进行线性过渡
size_t AudioOutput::Write(const int16_t* data, size_t samples, AudioSource source) {
    if (data == nullptr || samples == 0) return 0;

    std::lock_guard<std::mutex> lock(mutex_);
    if (codec_ == nullptr) return 0;

    if (source == AudioSource::kTts) last_tts_us_.store(esp_timer_get_time());

    
    if (!codec_->output_enabled()) {
        codec_->EnableOutput(true);
        applied_gain_ = (source == AudioSource::kLocal) ? local_gain_.load() : applied_gain_;
    }

    if (source == AudioSource::kTts) {
        // TTS 不使用软件调节增益
        codec_->WritePcm(data, static_cast<int>(samples));
        return samples;
    }

    const float target = local_gain_.load();
    // 增益没有变化，直接写入
    if (applied_gain_ == target && target == 1.0f) {
        codec_->WritePcm(data, static_cast<int>(samples));
        return samples;
    }

    // 一块之内线性过渡到目标增益：切歌/让路/唤醒静音都用这条路径，
    // 20ms 的斜坡听不出台阶，也不会在开关输出时产生咔哒。

    // 线性过渡到目标增益（在 samples 样本内完成）
    if (scratch_.size() < samples) {
        scratch_.resize(samples);
    }
    const float step = (target - applied_gain_) / static_cast<float>(samples);
    float start_gain = applied_gain_;
    for (size_t i = 0; i < samples; ++i) {
        start_gain += step;
        const float scaled = static_cast<float>(data[i]) * start_gain;
        scratch_[i]        = static_cast<int16_t>(std::lroundf(std::clamp(scaled, -32768.0f, 32767.0f)));
    }
    applied_gain_ = target;
    codec_->WritePcm(scratch_.data(), static_cast<int>(samples));
    return samples;
}
