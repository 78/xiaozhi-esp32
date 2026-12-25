#ifndef AUDIO_OUTPUT_H
#define AUDIO_OUTPUT_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

#include "audio_codec.h"

/// @brief 音源类别
enum class AudioSource {
    kTts,       // 云端下发的对话语音、提示音
    kLocal,     // TF 卡本地文件播放
};

/// @brief 音频输出设备抽象
/// @note 用于解决多输入源单一输出复用问题
class AudioOutput {
public:
    static AudioOutput& GetInstance();

    
    void    Initialize(AudioCodec* codec);
    bool    initialized() const { return codec_ != nullptr; }
    size_t  Write(const int16_t* data, size_t samples, AudioSource source);
    void    AcquireLocal();
    void    ReleaseLocal();
    bool    LocalActive() const;
    void    SetLocalGain(float gain);
    float   LocalGain() const { return local_gain_.load(); }
    void    SetOutputEnabled(bool enable);
    bool    TtsActive() const;

private:
    AudioOutput() = default;
    ~AudioOutput() = default;
    AudioOutput(const AudioOutput&)            = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    void TryCloseOutputUnlock();

    mutable std::mutex mutex_;
    AudioCodec*        codec_ = nullptr;

    int local_refs_ = 0;                    // 输出设备复用计数
    float applied_gain_ = 1.0f;             // 上一次实际用的增益
    std::atomic<float> local_gain_{1.0f};   // 本地音源目标增益（0-1.0）
    std::atomic<int64_t> last_tts_us_{0};   // 最新1次下发TTS数据的时刻（us）
    std::vector<int16_t> scratch_;          // 应用增益时的临时缓冲（复用，避免频繁分配）
};

#endif  // AUDIO_OUTPUT_H
