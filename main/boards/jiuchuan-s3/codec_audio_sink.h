#ifndef CODEC_AUDIO_SINK_H
#define CODEC_AUDIO_SINK_H

#include <functional>

#include "audio_codec.h"
#include "audio_output.h"
#include "my_audio_sink.h"

/// @brief 输出设备适配
/// @note 利用利用支适配my-audio-player的AudioSink接口
///       把PCM数据交给codec
class CodecAudioSink : public AudioSink {
public:
    using ActiveHook = std::function<void()>;

    CodecAudioSink(AudioCodec* codec, ActiveHook on_active);
    ~CodecAudioSink() = default;

    esp_err_t Open(const PcmFormat& fmt) override;
    esp_err_t Pause() override;
    esp_err_t Resume() override;
    size_t    Write(const void* data, size_t len) override;
    esp_err_t Close() override;

private:
    void NotifyActive();

    AudioCodec*  codec_;
    AudioOutput* output_;               //  唯一写入口
    ActiveHook   on_active_{nullptr};
    size_t       bytes_since_hook_{0};
    bool         opened_{false};
};

#endif  // CODEC_AUDIO_SINK_H
