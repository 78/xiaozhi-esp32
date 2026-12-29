#include "lite_audio_engine.h"

#include <esp_log.h>
#include <esp_wn_models.h>

#include "wake_words/esp_wakenet.h"
#include "wake_words/xiaozhi_wake.h"

#define TAG "LiteAudioEngine"

LiteAudioEngine::LiteAudioEngine() = default;
LiteAudioEngine::~LiteAudioEngine() = default;

bool LiteAudioEngine::Initialize(AudioCodec* codec, int frame_duration_ms,
                                 srmodel_list_t* models_list) {
    codec_ = codec;
    models_list_ = models_list;
    frame_samples_ = frame_duration_ms * 16000 / 1000;
    output_buffer_.reserve(frame_samples_);

    char* wakenet_model_name =
        models_list != nullptr ? esp_srmodel_filter(models_list, ESP_WN_PREFIX, nullptr) : nullptr;
    wake_word_model_name_ = wakenet_model_name != nullptr ? wakenet_model_name : "";
    has_wakenet_fallback_ = wakenet_model_name != nullptr;
#if CONFIG_USE_ESP_WAKE_WORD
    has_wakenet_fallback_ = has_wakenet_fallback_ || models_list == nullptr;
#endif
    should_have_wake_word_ = has_wakenet_fallback_;

    {
        std::lock_guard<std::mutex> lock(wake_word_mutex_);
        if (!CreateWakeWordLocked()) {
            return false;
        }
    }

    ESP_LOGI(TAG, "Initialized, WakeWord: %s",
             wake_word_
                 ? (wake_word_model_name_.empty() ? "XiaozhiWake" : wake_word_model_name_.c_str())
                 : "none");
    return true;
}

void LiteAudioEngine::Feed(std::vector<int16_t>&& data) {
    {
        std::lock_guard<std::mutex> lock(wake_word_mutex_);
        if (wake_word_enabled_ && wake_word_) {
            wake_word_->Feed(data);
        }
    }
    if (voice_processing_enabled_) {
        OutputRawAudio(data);
    }
}

void LiteAudioEngine::EnableWakeWordDetection(bool enable) {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    if (!wake_word_) {
        wake_word_enabled_ = false;
        return;
    }

    wake_word_enabled_ = enable;
    if (enable) {
        wake_word_->Start();
    } else {
        wake_word_->Stop();
    }
}

void LiteAudioEngine::EnableVoiceProcessing(bool enable) {
    voice_processing_enabled_ = enable;
    if (!enable) {
        std::lock_guard<std::mutex> lock(output_mutex_);
        output_buffer_.clear();
    }
}

void LiteAudioEngine::EnableDeviceAec(bool enable) {
    if (enable) {
        ESP_LOGW(TAG, "Device AEC is not supported by the lite engine");
    }
}

bool LiteAudioEngine::HasWakeWord() const {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    return wake_word_ != nullptr;
}

std::vector<std::string> LiteAudioEngine::GetWakeWords() const {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    return wake_word_ ? wake_word_->GetWakeWords() : std::vector<std::string>{};
}

std::string LiteAudioEngine::GetWakeWordModelName() const { return wake_word_model_name_; }

bool LiteAudioEngine::IsWakeWordDetectionEnabled() const { return wake_word_enabled_; }

bool LiteAudioEngine::IsVoiceProcessingEnabled() const { return voice_processing_enabled_; }

size_t LiteAudioEngine::GetFeedSize() const {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    if (wake_word_) {
        return wake_word_->GetFeedSize();
    }
    return frame_samples_;
}

void LiteAudioEngine::OnWakeWordDetected(
    std::function<void(const std::string& wake_word)> callback) {
    wake_word_detected_callback_ = std::move(callback);
}

void LiteAudioEngine::OnOutput(std::function<void(std::vector<int16_t>&& data)> callback) {
    output_callback_ = std::move(callback);
}

void LiteAudioEngine::OnVadStateChange(std::function<void(bool speaking)> callback) {
    vad_state_change_callback_ = std::move(callback);
}

void LiteAudioEngine::SetVoiceCommands(const std::vector<VoiceCommandSpec>& commands) {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    voice_commands_ = commands;
    if (xiaozhi_wake_ != nullptr) {
        xiaozhi_wake_->SetVoiceCommands(voice_commands_);
    }
}

void LiteAudioEngine::SetVoiceCommandEnabled(const std::string& name, bool enabled) {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    for (auto& cmd : voice_commands_) {
        if (cmd.name == name) {
            cmd.enabled = enabled;
            break;
        }
    }
    if (xiaozhi_wake_ != nullptr) {
        xiaozhi_wake_->SetVoiceCommandEnabled(name, enabled);
    }
}

void LiteAudioEngine::SetLocalCommandsActive(bool active) {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    local_commands_active_ = active;
    if (xiaozhi_wake_ != nullptr) {
        xiaozhi_wake_->SetLocalCommandsActive(active);
    }
}

void LiteAudioEngine::OnVoiceCommandDetected(
    std::function<void(const std::string& name)> callback) {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    voice_command_detected_callback_ = std::move(callback);
}

void LiteAudioEngine::EncodeWakeWordData() {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    if (wake_word_) {
        wake_word_->EncodeWakeWordData();
    }
}

bool LiteAudioEngine::GetWakeWordOpus(std::vector<uint8_t>& opus) {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    return wake_word_ && wake_word_->GetWakeWordOpus(opus);
}

const std::string& LiteAudioEngine::GetLastDetectedWakeWord() const {
    return wake_word_ ? wake_word_->GetLastDetectedWakeWord() : empty_wake_word_;
}

void LiteAudioEngine::ReleaseWakeWordResources() {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    wake_word_enabled_ = false;
    xiaozhi_wake_ = nullptr;
    if (wake_word_) {
        wake_word_->Stop();
        wake_word_.reset();
        ESP_LOGI(TAG, "Released standalone WakeNet resources");
    }
}

bool LiteAudioEngine::RestoreWakeWordResources() {
    std::lock_guard<std::mutex> lock(wake_word_mutex_);
    return CreateWakeWordLocked();
}

bool LiteAudioEngine::CreateWakeWordLocked() {
    if (wake_word_) {
        return true;
    }

    // Probe assets index.json before allocating XiaozhiWake (~6.5 KB) so non-XZ boards pay
    // zero SRAM overhead during initialization and WakeNet fallback.
    XiaozhiWake::AssetsConfig xz_cfg;
    if (XiaozhiWake::ParseAssetsConfig(xz_cfg)) {
        auto xz_wake = std::make_unique<XiaozhiWake>();
        if (xz_wake->InitializeWithConfig(codec_, xz_cfg)) {
            should_have_wake_word_ = true;
            wake_word_model_name_.clear();
            xz_wake->OnWakeWordDetected([this](const std::string& detected_wake_word) {
                wake_word_enabled_ = false;
                if (wake_word_detected_callback_) {
                    wake_word_detected_callback_(detected_wake_word);
                }
            });
            xz_wake->OnVoiceCommandDetected([this](const std::string& name) {
                if (voice_command_detected_callback_) {
                    voice_command_detected_callback_(name);
                }
            });
            xz_wake->SetLocalCommandsActive(local_commands_active_);
            if (!voice_commands_.empty()) {
                xz_wake->SetVoiceCommands(voice_commands_);
            }
            xiaozhi_wake_ = xz_wake.get();
            wake_word_ = std::move(xz_wake);
            return true;
        }
        // Release failed XiaozhiWake immediately before attempting WakeNet fallback.
        xz_wake.reset();
        ESP_LOGW(TAG, "Failed to initialize XiaozhiWake; checking WakeNet fallback");
    }

    if (!has_wakenet_fallback_) {
        return true;
    }

    auto wake_word = std::make_unique<EspWakeNet>();
    wake_word->OnWakeWordDetected([this](const std::string& detected_wake_word) {
        wake_word_enabled_ = false;
        if (wake_word_detected_callback_) {
            wake_word_detected_callback_(detected_wake_word);
        }
    });
    if (!wake_word->Initialize(codec_, models_list_)) {
        ESP_LOGE(TAG, "Failed to initialize standalone WakeNet");
        return false;
    }
    wake_word_ = std::move(wake_word);
    return true;
}

void LiteAudioEngine::OutputRawAudio(const std::vector<int16_t>& data) {
    if (!output_callback_ || codec_ == nullptr) {
        return;
    }

    std::lock_guard<std::mutex> lock(output_mutex_);
    const size_t channels = codec_->input_channels();
    if (channels <= 1) {
        output_buffer_.insert(output_buffer_.end(), data.begin(), data.end());
    } else {
        for (size_t i = 0; i < data.size(); i += channels) {
            output_buffer_.push_back(data[i]);
        }
    }

    while (output_buffer_.size() >= static_cast<size_t>(frame_samples_)) {
        if (output_buffer_.size() == static_cast<size_t>(frame_samples_)) {
            output_callback_(std::move(output_buffer_));
            output_buffer_.clear();
            output_buffer_.reserve(frame_samples_);
        } else {
            output_callback_(std::vector<int16_t>(output_buffer_.begin(),
                                                  output_buffer_.begin() + frame_samples_));
            output_buffer_.erase(output_buffer_.begin(), output_buffer_.begin() + frame_samples_);
        }
    }
}
