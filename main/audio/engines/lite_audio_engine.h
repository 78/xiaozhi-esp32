#ifndef LITE_AUDIO_ENGINE_H
#define LITE_AUDIO_ENGINE_H

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "audio_engine.h"

class WakeWord;
class XiaozhiWake;

class LiteAudioEngine : public AudioEngine {
public:
    LiteAudioEngine();
    ~LiteAudioEngine() override;

    bool Initialize(AudioCodec* codec, int frame_duration_ms, srmodel_list_t* models_list) override;
    void Feed(std::vector<int16_t>&& data) override;

    void EnableWakeWordDetection(bool enable) override;
    void EnableVoiceProcessing(bool enable) override;
    void EnableDeviceAec(bool enable) override;

    bool HasWakeWord() const override;
    bool IsWakeWordDetectionEnabled() const override;
    bool IsVoiceProcessingEnabled() const override;
    bool IsAfeWakeWord() const override { return false; }
    std::vector<std::string> GetWakeWords() const override;
    std::string GetWakeWordModelName() const override;
    size_t GetFeedSize() const override;

    // Release the standalone WakeNet allocation while it cannot be used, then
    // recreate it before wake word detection is enabled again.
    void ReleaseWakeWordResources();
    bool RestoreWakeWordResources();

    void OnWakeWordDetected(std::function<void(const std::string& wake_word)> callback) override;
    void OnOutput(std::function<void(std::vector<int16_t>&& data)> callback) override;
    void OnVadStateChange(std::function<void(bool speaking)> callback) override;

    void SetVoiceCommands(const std::vector<VoiceCommandSpec>& commands) override;
    void SetVoiceCommandEnabled(const std::string& name, bool enabled) override;
    void SetLocalCommandsActive(bool active) override;
    void OnVoiceCommandDetected(std::function<void(const std::string& name)> callback) override;

    void EncodeWakeWordData() override;
    bool GetWakeWordOpus(std::vector<uint8_t>& opus) override;
    const std::string& GetLastDetectedWakeWord() const override;

private:
    AudioCodec* codec_ = nullptr;
    std::unique_ptr<WakeWord> wake_word_;
    XiaozhiWake* xiaozhi_wake_ = nullptr;  // Non-owning typed view when wake_word_ is XiaozhiWake
    srmodel_list_t* models_list_ = nullptr;
    std::string wake_word_model_name_;
    bool has_wakenet_fallback_ = false;
    bool should_have_wake_word_ = false;
    bool local_commands_active_ = false;
    std::atomic<bool> wake_word_enabled_ = false;
    std::atomic<bool> voice_processing_enabled_ = false;
    int frame_samples_ = 0;
    std::vector<int16_t> output_buffer_;
    std::vector<VoiceCommandSpec> voice_commands_;
    std::mutex output_mutex_;
    mutable std::mutex wake_word_mutex_;

    std::function<void(const std::string&)> wake_word_detected_callback_;
    std::function<void(const std::string&)> voice_command_detected_callback_;
    std::function<void(std::vector<int16_t>&&)> output_callback_;
    std::function<void(bool)> vad_state_change_callback_;
    std::string empty_wake_word_;

    bool CreateWakeWordLocked();
    void OutputRawAudio(const std::vector<int16_t>& data);
};

#endif
