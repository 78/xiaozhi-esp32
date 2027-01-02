#include "afe_audio_engine.h"

#include <cassert>
#include <cstring>
#include <string_view>
#include <vector>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_vadn_models.h>

#include "audio_service.h"
#include "wake_words/esp_multinet.h"
#include "wake_words/xiaozhi_wake.h"

#define TAG "AfeAudioEngine"

#if CONFIG_USE_AUDIO_PROCESSOR
static constexpr bool kUseAfeForVoiceProcessing = true;
#else
static constexpr bool kUseAfeForVoiceProcessing = false;
#endif

AfeAudioEngine::AfeAudioEngine() { event_group_ = xEventGroupCreate(); }

AfeAudioEngine::~AfeAudioEngine() {
    {
        std::unique_lock<std::mutex> lock(wake_word_mutex_);
        wake_word_cv_.wait(lock, [this]() { return !wake_word_encode_task_running_; });
    }
    if (aec_task_ != nullptr) {
        {
            std::lock_guard<std::mutex> lock(input_buffer_mutex_);
            aec_stop_.store(true);
            aec_cv_.notify_all();
        }
        while (!aec_task_exited_.load()) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        aec_task_ = nullptr;
    }
    if (xz_aec_ != nullptr) {
        xz_aec_destroy(xz_aec_);
        xz_aec_ = nullptr;
    }
    if (aec_task_stack_ != nullptr) {
        heap_caps_free(aec_task_stack_);
    }
    if (aec_task_buffer_ != nullptr) {
        heap_caps_free(aec_task_buffer_);
    }
    xiaozhi_wake_.reset();
    esp_multinet_.reset();
    if (afe_data_ != nullptr) {
        afe_iface_->destroy(afe_data_);
    }
    if (processing_task_stack_ != nullptr) {
        heap_caps_free(processing_task_stack_);
    }
    if (processing_task_buffer_ != nullptr) {
        heap_caps_free(processing_task_buffer_);
    }
    if (wake_word_encode_task_stack_ != nullptr) {
        heap_caps_free(wake_word_encode_task_stack_);
    }
    if (wake_word_encode_task_buffer_ != nullptr) {
        heap_caps_free(wake_word_encode_task_buffer_);
    }
    if (owns_models_ && models_ != nullptr) {
        esp_srmodel_deinit(models_);
    }
    if (event_group_ != nullptr) {
        vEventGroupDelete(event_group_);
    }
}

void AfeAudioEngine::CleanupPartialInit() {
    if (aec_task_ != nullptr) {
        {
            std::lock_guard<std::mutex> lock(input_buffer_mutex_);
            aec_stop_.store(true);
            aec_cv_.notify_all();
        }
        while (!aec_task_exited_.load()) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        aec_task_ = nullptr;
    }
    if (afe_data_ != nullptr) {
        afe_iface_->destroy(afe_data_);
        afe_data_ = nullptr;
    }
    afe_iface_ = nullptr;
    if (xz_aec_ != nullptr) {
        xz_aec_destroy(xz_aec_);
        xz_aec_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(voice_commands_mutex_);
        xiaozhi_wake_.reset();
    }
    esp_multinet_.reset();
    wake_detector_ = WakeDetector::kNone;
    wake_words_.clear();
    wake_word_model_name_.clear();
    if (owns_models_ && models_ != nullptr) {
        esp_srmodel_deinit(models_);
    }
    models_ = nullptr;
    owns_models_ = false;
    codec_ = nullptr;
    frame_samples_ = 0;
}

bool AfeAudioEngine::Initialize(AudioCodec* codec, int frame_duration_ms,
                                srmodel_list_t* models_list) {
    if (afe_data_ != nullptr || (codec_ != nullptr && !kUseAfeForVoiceProcessing &&
                                 wake_detector_ == WakeDetector::kNone)) {
        return true;
    }
    if (event_group_ == nullptr) {
        ESP_LOGE(TAG, "Event group is null");
        return false;
    }
    if (codec == nullptr || frame_duration_ms <= 0) {
        ESP_LOGE(TAG, "Invalid audio engine parameters");
        return false;
    }

    codec_ = codec;
    frame_samples_ = frame_duration_ms * 16000 / 1000;
    output_buffer_.reserve(frame_samples_);

    if (models_list == nullptr) {
        models_ = esp_srmodel_init("model");
        owns_models_ = models_ != nullptr;
    } else {
        models_ = models_list;
        owns_models_ = false;
    }

    char* wakenet_model_name = nullptr;
    char* multinet_model_name = nullptr;
    if (models_ != nullptr && models_->num > 0) {
        wakenet_model_name = esp_srmodel_filter(models_, ESP_WN_PREFIX, nullptr);
        multinet_model_name = esp_srmodel_filter(models_, ESP_MN_PREFIX, nullptr);
        wake_word_model_name_ = wakenet_model_name != nullptr ? wakenet_model_name : "";
        for (int i = 0; i < models_->num; ++i) {
            ESP_LOGI(TAG, "Model %d: %s", i, models_->model_name[i]);
        }
    }

    // Prefer XiaozhiWake if assets partition ships a xiaozhi_wake (.xzwk) dynamic model.
    // Probe index.json before allocating XiaozhiWake (~6.5 KB) so non-XZ boards pay zero RAM.
    XiaozhiWake::AssetsConfig xz_cfg;
    if (XiaozhiWake::ParseAssetsConfig(xz_cfg)) {
        auto xz_candidate = std::make_unique<XiaozhiWake>();
        if (xz_candidate->InitializeWithConfig(codec_, xz_cfg)) {
            xz_candidate->OnWakeWordDetected([this](const std::string& wake_word) {
                last_detected_wake_word_ = wake_word;
                xEventGroupClearBits(event_group_, kWakeWordEnabled);
                UpdateActiveState();
                if (wake_word_detected_callback_) {
                    wake_word_detected_callback_(wake_word);
                }
            });
            xz_candidate->OnVoiceCommandDetected([this](const std::string& name) {
                std::function<void(const std::string&)> cb;
                {
                    std::lock_guard<std::mutex> lock(voice_commands_mutex_);
                    cb = voice_command_detected_callback_;
                }
                if (cb) {
                    cb(name);
                }
            });
            {
                std::lock_guard<std::mutex> lock(voice_commands_mutex_);
                xz_candidate->SetLocalCommandsActive(local_commands_active_);
                if (!voice_commands_.empty()) {
                    xz_candidate->SetVoiceCommands(voice_commands_);
                }
                wake_detector_ = WakeDetector::kXiaozhiWake;
                xiaozhi_wake_ = std::move(xz_candidate);
            }
        } else {
            xz_candidate.reset();
            ESP_LOGW(TAG, "Failed to initialize XiaozhiWake; falling back to SR models");
        }
    }
    if (wake_detector_ == WakeDetector::kNone && multinet_model_name != nullptr) {
        wake_detector_ = WakeDetector::kEspMultiNet;
        esp_multinet_ = std::make_unique<EspMultiNet>();
        esp_multinet_->OnWakeWordDetected([this](const std::string& wake_word) {
            last_detected_wake_word_ = wake_word;
            xEventGroupClearBits(event_group_, kWakeWordEnabled);
            UpdateActiveState();
            if (wake_word_detected_callback_) {
                wake_word_detected_callback_(wake_word);
            }
        });
        if (!esp_multinet_->Initialize(codec_, models_)) {
            ESP_LOGE(TAG, "Failed to initialize MultiNet wake-word detector");
            CleanupPartialInit();
            return false;
        }
    } else if (wake_detector_ == WakeDetector::kNone && wakenet_model_name != nullptr) {
        wake_detector_ = WakeDetector::kEspWakeNet;
#if CONFIG_SEND_WAKE_WORD_DATA
        if (!wake_word_audio_cache_.Initialize(16000 * 2)) {
            ESP_LOGW(TAG, "Wake-word audio upload disabled: PSRAM cache allocation failed");
        }
#endif
    }

    const bool needs_afe = kUseAfeForVoiceProcessing || wake_detector_ != WakeDetector::kNone;
    if (!needs_afe) {
        ESP_LOGI(TAG, "Initialized as raw engine because AFE features are disabled");
        return true;
    }

    std::string input_format;
    if (codec_->input_reference()) {
        xz_aec_config_t xz_aec_cfg = xz_aec_default_config();
        xz_aec_ = xz_aec_create(&xz_aec_cfg);
        if (xz_aec_ == nullptr) {
            ESP_LOGE(TAG, "Failed to create XiaozhiAEC instance");
            CleanupPartialInit();
            return false;
        }
        // XiaozhiAEC consumes interleaved M+R upstream and feeds echo-cancelled mono PCM to AFE.
        input_format = "M";
    } else {
        for (int i = 0; i < codec_->input_channels(); ++i) {
            input_format.push_back('M');
        }
    }

    char* vad_model_name =
        models_ == nullptr ? nullptr : esp_srmodel_filter(models_, ESP_VADN_PREFIX, nullptr);
    afe_config_t* afe_config =
        afe_config_init(input_format.c_str(), models_, AFE_TYPE_FD, AFE_MODE_LOW_COST);
    if (afe_config == nullptr) {
        ESP_LOGE(TAG, "Failed to create AFE configuration");
        CleanupPartialInit();
        return false;
    }

    // Device-side AEC is handled exclusively by xiaozhi-aec upstream; ESP-SR AEC is disabled.
    afe_config->aec_init = false;
    afe_config->ns_init = false;
    afe_config->vad_init = kUseAfeForVoiceProcessing;
    afe_config->vad_mode = VAD_MODE_0;
    afe_config->vad_min_noise_ms = 100;
    if (vad_model_name != nullptr) {
        afe_config->vad_model_name = vad_model_name;
    }
    afe_config->wakenet_init = wake_detector_ == WakeDetector::kEspWakeNet;
    afe_config->wakenet_model_name = nullptr;
    afe_config->wakenet_model_name_2 = nullptr;
    if (wake_detector_ == WakeDetector::kEspWakeNet && models_ != nullptr) {
        std::vector<char*> wakenet_models;
        for (int i = 0; i < models_->num; ++i) {
            char* name = models_->model_name[i];
            if (name != nullptr && strncmp(name, ESP_WN_PREFIX, strlen(ESP_WN_PREFIX)) == 0) {
                wakenet_models.push_back(name);
            }
        }
        if (!wakenet_models.empty()) {
            afe_config->wakenet_model_name = wakenet_models[0];
        }
        if (wakenet_models.size() > 1) {
            afe_config->wakenet_model_name_2 = wakenet_models[1];
        }
        // Only the two models selected above are active in the AFE.
        wake_words_.clear();
        for (auto name : {afe_config->wakenet_model_name, afe_config->wakenet_model_name_2}) {
            if (name == nullptr) {
                continue;
            }
            auto words = esp_srmodel_get_wake_words(models_, name);
            if (words == nullptr) {
                continue;
            }
            std::string_view remaining(words);
            while (!remaining.empty()) {
                const auto end = remaining.find(';');
                const auto word = remaining.substr(0, end);
                if (!word.empty()) {
                    wake_words_.emplace_back(word);
                }
                if (end == std::string_view::npos) {
                    break;
                }
                remaining.remove_prefix(end + 1);
            }
        }
    }
    afe_config->agc_init = false;
    afe_config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;

    ESP_LOGI(TAG, "Before AFE create: free=%u min=%u largest=%u",
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    afe_iface_ = esp_afe_handle_from_config(afe_config);
    if (afe_iface_ != nullptr) {
        afe_data_ = afe_iface_->create_from_config(afe_config);
    }
    afe_config_free(afe_config);

    if (afe_iface_ == nullptr || afe_data_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create FD AFE instance");
        afe_iface_ = nullptr;
        afe_data_ = nullptr;
        CleanupPartialInit();
        return false;
    }

    if (wake_detector_ == WakeDetector::kEspWakeNet) {
        afe_iface_->disable_wakenet(afe_data_);
    }
    afe_iface_->print_pipeline(afe_data_);

    if (processing_task_stack_ == nullptr) {
        processing_task_stack_ = static_cast<StackType_t*>(
            heap_caps_malloc(kProcessingTaskStackSize, MALLOC_CAP_SPIRAM));
    }
    if (processing_task_buffer_ == nullptr) {
        processing_task_buffer_ =
            static_cast<StaticTask_t*>(heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL));
    }
    if (processing_task_stack_ == nullptr || processing_task_buffer_ == nullptr) {
        ESP_LOGE(TAG, "Failed to allocate AFE processing task memory");
        CleanupPartialInit();
        return false;
    }

    if (xz_aec_ != nullptr) {
        if (aec_task_stack_ == nullptr) {
            aec_task_stack_ = static_cast<StackType_t*>(
                heap_caps_malloc(kProcessingTaskStackSize, MALLOC_CAP_SPIRAM));
        }
        if (aec_task_buffer_ == nullptr) {
            aec_task_buffer_ = static_cast<StaticTask_t*>(
                heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL));
        }
        if (aec_task_stack_ == nullptr || aec_task_buffer_ == nullptr) {
            ESP_LOGE(TAG, "Failed to allocate XiaozhiAEC task memory");
            CleanupPartialInit();
            return false;
        }
    }

    if (xz_aec_ != nullptr) {
        aec_stop_.store(false);
        aec_task_exited_.store(false);
        aec_task_ = xTaskCreateStaticPinnedToCore(
            [](void* arg) {
                auto* engine = static_cast<AfeAudioEngine*>(arg);
                engine->AecTask();
                engine->aec_task_exited_.store(true);
                vTaskDelete(nullptr);
            },
            "audio_xzaec", kProcessingTaskStackSize, this, 4, aec_task_stack_, aec_task_buffer_, 1);
        if (aec_task_ == nullptr) {
            ESP_LOGE(TAG, "Failed to create XiaozhiAEC task");
            afe_iface_->destroy(afe_data_);
            afe_data_ = nullptr;
            CleanupPartialInit();
            return false;
        }
    }

    processing_task_ = xTaskCreateStatic(
        [](void* arg) {
            auto* engine = static_cast<AfeAudioEngine*>(arg);
            engine->ProcessingTask();
            vTaskDelete(nullptr);
        },
        "audio_afe", kProcessingTaskStackSize, this, 3, processing_task_stack_,
        processing_task_buffer_);
    if (processing_task_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create AFE processing task, internal free=%u largest=%u",
                 heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        CleanupPartialInit();
        return false;
    }

    const char* detector =
        wake_detector_ == WakeDetector::kXiaozhiWake
            ? "XiaozhiWake"
            : (wake_detector_ == WakeDetector::kEspWakeNet
                   ? "WakeNet"
                   : (wake_detector_ == WakeDetector::kEspMultiNet ? "MultiNet" : "none"));
    ESP_LOGI(TAG, "Initialized FD AFE, AEC: %s, detector: %s, NS: off, feed: %d, fetch: %d",
             xz_aec_ != nullptr ? "XiaozhiAEC" : "off", detector,
             afe_iface_->get_feed_chunksize(afe_data_), afe_iface_->get_fetch_chunksize(afe_data_));
    ESP_LOGI(TAG, "After AFE create: free=%u min=%u largest=%u",
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return true;
}

void AfeAudioEngine::Feed(std::vector<int16_t>&& data) {
    EventBits_t bits = xEventGroupGetBits(event_group_);
    if ((bits & kVoiceProcessingEnabled) && !kUseAfeForVoiceProcessing) {
        OutputRawAudio(data);
    }
    if (afe_data_ == nullptr || (bits & kAfeActive) == 0) {
        return;
    }

    std::lock_guard<std::mutex> lock(input_buffer_mutex_);
    if ((xEventGroupGetBits(event_group_) & kAfeActive) == 0) {
        return;
    }
    if (xz_aec_ != nullptr) {
        const size_t channels = static_cast<size_t>(codec_->input_channels());
        const size_t max_buffered = 1600 * channels;  // Bound queue to <= 100 ms
        if (input_buffer_.size() + data.size() > max_buffered) {
            const size_t excess = (input_buffer_.size() + data.size()) - max_buffered;
            const size_t drop = ((excess + channels - 1) / channels) * channels;
            if (drop < input_buffer_.size()) {
                input_buffer_.erase(input_buffer_.begin(), input_buffer_.begin() + drop);
            } else {
                input_buffer_.clear();
            }
        }
        input_buffer_.insert(input_buffer_.end(), data.begin(), data.end());
        if (input_buffer_.size() >= static_cast<size_t>(xz_aec_get_chunksize(xz_aec_)) * channels) {
            aec_cv_.notify_one();
        }
        return;
    }
    input_buffer_.insert(input_buffer_.end(), data.begin(), data.end());
    size_t chunk_size = afe_iface_->get_feed_chunksize(afe_data_) * codec_->input_channels();
    while (input_buffer_.size() >= chunk_size) {
        afe_iface_->feed(afe_data_, input_buffer_.data());
        input_buffer_.erase(input_buffer_.begin(), input_buffer_.begin() + chunk_size);
    }
}

void AfeAudioEngine::EnableWakeWordDetection(bool enable) {
    if (!HasWakeWord()) {
        return;
    }

    // WakeNet enable/disable on the AFE instance is applied by ProcessingTask
    // (see ApplyAfeControls), driven by the kWakeWordEnabled bit.
    if (enable) {
        if (wake_detector_ == WakeDetector::kEspMultiNet) {
            esp_multinet_->Start();
        } else if (wake_detector_ == WakeDetector::kXiaozhiWake) {
            xiaozhi_wake_->Start();
        }
        xEventGroupSetBits(event_group_, kWakeWordEnabled);
    } else {
        xEventGroupClearBits(event_group_, kWakeWordEnabled);
        if (wake_detector_ == WakeDetector::kEspMultiNet) {
            esp_multinet_->Stop();
        } else if (wake_detector_ == WakeDetector::kXiaozhiWake) {
            xiaozhi_wake_->Stop();
        }
    }
    UpdateActiveState();
}

void AfeAudioEngine::EnableVoiceProcessing(bool enable) {
    if (enable) {
        xEventGroupSetBits(event_group_, kVoiceProcessingEnabled);
    } else {
        xEventGroupClearBits(event_group_, kVoiceProcessingEnabled);
        is_speaking_ = false;
    }
    UpdateActiveState();
}

void AfeAudioEngine::EnableDeviceAec(bool enable) {
    device_aec_enabled_.store(enable);
    if (enable && (codec_ == nullptr || !codec_->input_reference())) {
        ESP_LOGW(TAG, "Device AEC requires a playback reference channel");
    }
}

bool AfeAudioEngine::HasWakeWord() const { return wake_detector_ != WakeDetector::kNone; }

std::vector<std::string> AfeAudioEngine::GetWakeWords() const {
    if (xiaozhi_wake_)
        return xiaozhi_wake_->GetWakeWords();
    return esp_multinet_ ? esp_multinet_->GetWakeWords() : wake_words_;
}

std::string AfeAudioEngine::GetWakeWordModelName() const {
    // Expose the WakeNet id only when WakeNet is the active detector. When the
    // model list carries a MultiNet model it takes precedence, and the startup
    // hint must fall back to the phrases MultiNet reports instead of
    // advertising a WakeNet phrase the device does not answer to.
    return wake_detector_ == WakeDetector::kEspWakeNet ? wake_word_model_name_ : std::string{};
}

bool AfeAudioEngine::IsWakeWordDetectionEnabled() const {
    return event_group_ != nullptr && (xEventGroupGetBits(event_group_) & kWakeWordEnabled) != 0;
}

bool AfeAudioEngine::IsVoiceProcessingEnabled() const {
    return event_group_ != nullptr &&
           (xEventGroupGetBits(event_group_) & kVoiceProcessingEnabled) != 0;
}

size_t AfeAudioEngine::GetFeedSize() const {
    return afe_data_ == nullptr ? frame_samples_ : afe_iface_->get_feed_chunksize(afe_data_);
}

void AfeAudioEngine::OnWakeWordDetected(
    std::function<void(const std::string& wake_word)> callback) {
    wake_word_detected_callback_ = std::move(callback);
}

void AfeAudioEngine::OnOutput(std::function<void(std::vector<int16_t>&& data)> callback) {
    output_callback_ = std::move(callback);
}

void AfeAudioEngine::OnVadStateChange(std::function<void(bool speaking)> callback) {
    vad_state_change_callback_ = std::move(callback);
}

void AfeAudioEngine::SetVoiceCommands(const std::vector<VoiceCommandSpec>& commands) {
    std::lock_guard<std::mutex> lock(voice_commands_mutex_);
    voice_commands_ = commands;
    if (xiaozhi_wake_) {
        xiaozhi_wake_->SetVoiceCommands(voice_commands_);
    }
}

void AfeAudioEngine::SetVoiceCommandEnabled(const std::string& name, bool enabled) {
    std::lock_guard<std::mutex> lock(voice_commands_mutex_);
    for (auto& cmd : voice_commands_) {
        if (cmd.name == name) {
            cmd.enabled = enabled;
            break;
        }
    }
    if (xiaozhi_wake_) {
        xiaozhi_wake_->SetVoiceCommandEnabled(name, enabled);
    }
}

void AfeAudioEngine::SetLocalCommandsActive(bool active) {
    std::lock_guard<std::mutex> lock(voice_commands_mutex_);
    local_commands_active_ = active;
    if (xiaozhi_wake_) {
        xiaozhi_wake_->SetLocalCommandsActive(active);
    }
}

void AfeAudioEngine::OnVoiceCommandDetected(std::function<void(const std::string& name)> callback) {
    std::lock_guard<std::mutex> lock(voice_commands_mutex_);
    voice_command_detected_callback_ = std::move(callback);
}

void AfeAudioEngine::UpdateActiveState() {
    std::lock_guard<std::mutex> state_lock(state_mutex_);
    EventBits_t bits = xEventGroupGetBits(event_group_);
    const bool afe_active =
        afe_data_ != nullptr && ((bits & kWakeWordEnabled) ||
                                 (kUseAfeForVoiceProcessing && (bits & kVoiceProcessingEnabled)));
    if (afe_active) {
        xEventGroupSetBits(event_group_, kAfeActive);
        std::lock_guard<std::mutex> lock(input_buffer_mutex_);
        aec_cv_.notify_one();
    } else {
        xEventGroupClearBits(event_group_, kAfeActive);
        control_generation_.fetch_add(1);
        std::lock_guard<std::mutex> lock(input_buffer_mutex_);
        input_buffer_.clear();
        if (afe_data_ != nullptr) {
            // Don't call reset_buffer() here: this runs in the main task while
            // ProcessingTask may be inside fetch_with_delay() on the same AFE
            // instance, and a concurrent reset corrupts the ring buffer state.
            // Defer the reset to ProcessingTask, which owns the fetch side.
            reset_pending_ = true;
        }
    }
    if ((bits & kVoiceProcessingEnabled) == 0) {
        // output_buffer_ is owned by the task that produces output frames,
        // so let that task clear it instead of racing with it here.
        output_reset_pending_ = true;
    }
    afe_control_dirty_ = true;
}

void AfeAudioEngine::ApplyAfeControls() {
    EventBits_t bits = xEventGroupGetBits(event_group_);
    if (wake_detector_ == WakeDetector::kEspWakeNet) {
        if (bits & kWakeWordEnabled) {
            afe_iface_->enable_wakenet(afe_data_);
        } else {
            afe_iface_->disable_wakenet(afe_data_);
        }
    }
}

void AfeAudioEngine::ApplyPendingReset() {
    if (!reset_pending_.exchange(false)) {
        return;
    }
    // Discard audio recorded before (re)activation. Holding input_buffer_mutex_
    // serializes the reset against Feed(); fetch/reset both run in this task.
    if (xz_aec_ != nullptr) {
        std::lock_guard<std::mutex> feed_lock(afe_feed_mutex_);
        {
            std::lock_guard<std::mutex> lock(input_buffer_mutex_);
            input_buffer_.clear();
        }
        aec_reset_pending_.store(true);
        afe_iface_->reset_buffer(afe_data_);
        return;
    }
    std::lock_guard<std::mutex> lock(input_buffer_mutex_);
    input_buffer_.clear();
    afe_iface_->reset_buffer(afe_data_);
}

void AfeAudioEngine::AecTask() {
    const size_t chunk = static_cast<size_t>(xz_aec_get_chunksize(xz_aec_));
    const size_t channels = static_cast<size_t>(codec_->input_channels());
    const size_t interleaved_chunk = chunk * channels;
    const size_t afe_feed_chunk = static_cast<size_t>(afe_iface_->get_feed_chunksize(afe_data_));

    std::vector<int16_t> raw_chunk(interleaved_chunk);
    std::vector<int16_t> mic_buf(chunk);
    std::vector<int16_t> ref_buf(chunk);
    std::vector<int16_t> out_buf(chunk);
    std::vector<int16_t> mono_buf;
    mono_buf.reserve(afe_feed_chunk + chunk);
    bool last_aec_on = false;

    while (!aec_stop_.load()) {
        {
            std::unique_lock<std::mutex> lock(input_buffer_mutex_);
            aec_cv_.wait(lock, [this, interleaved_chunk]() {
                return aec_stop_.load() || ((xEventGroupGetBits(event_group_) & kAfeActive) != 0 &&
                                            input_buffer_.size() >= interleaved_chunk);
            });
            if (aec_stop_.load()) {
                break;
            }
            if ((xEventGroupGetBits(event_group_) & kAfeActive) == 0 ||
                input_buffer_.size() < interleaved_chunk) {
                continue;
            }
            memcpy(raw_chunk.data(), input_buffer_.data(), interleaved_chunk * sizeof(int16_t));
            input_buffer_.erase(input_buffer_.begin(), input_buffer_.begin() + interleaved_chunk);
        }

        if (aec_reset_pending_.exchange(false)) {
            xz_aec_reset(xz_aec_);
            mono_buf.clear();
            last_aec_on = false;
        }

        for (size_t i = 0; i < chunk; ++i) {
            mic_buf[i] = raw_chunk[i * channels];
            ref_buf[i] = raw_chunk[i * channels + (channels - 1)];
        }

        EventBits_t bits = xEventGroupGetBits(event_group_);
        const bool aec_on = (bits & kWakeWordEnabled) ||
                            (device_aec_enabled_.load() && (bits & kVoiceProcessingEnabled));
        if (aec_on) {
            if (!last_aec_on) {
                xz_aec_reset(xz_aec_);
            }
            xz_aec_process(xz_aec_, mic_buf.data(), ref_buf.data(), out_buf.data());
        } else {
            memcpy(out_buf.data(), mic_buf.data(), chunk * sizeof(int16_t));
        }
        last_aec_on = aec_on;

        mono_buf.insert(mono_buf.end(), out_buf.begin(), out_buf.end());
        while (mono_buf.size() >= afe_feed_chunk) {
            std::lock_guard<std::mutex> feed_lock(afe_feed_mutex_);
            if (aec_reset_pending_.load()) {
                mono_buf.clear();
                break;
            }
            if ((xEventGroupGetBits(event_group_) & kAfeActive) != 0) {
                afe_iface_->feed(afe_data_, mono_buf.data());
            }
            mono_buf.erase(mono_buf.begin(), mono_buf.begin() + afe_feed_chunk);
        }
    }
}

void AfeAudioEngine::ProcessingTask() {
    while (true) {
        xEventGroupWaitBits(event_group_, kAfeActive, pdFALSE, pdTRUE, portMAX_DELAY);
        ApplyPendingReset();
        if ((xEventGroupGetBits(event_group_) & kAfeActive) == 0) {
            continue;
        }
        if (afe_control_dirty_.exchange(false)) {
            // WakeNet/AEC toggles are not safe against a concurrent fetch,
            // so they are applied here, in the task that owns the fetch side.
            ApplyAfeControls();
        }
        const uint32_t generation = control_generation_.load();
        auto* result = afe_iface_->fetch_with_delay(afe_data_, portMAX_DELAY);
        if (generation != control_generation_.load() ||
            (xEventGroupGetBits(event_group_) & kAfeActive) == 0) {
            // A disable/re-enable may make an old blocked fetch return after the
            // AFE is active again. Reset immediately and never process that frame.
            ApplyPendingReset();
            continue;
        }
        if (result == nullptr || result->ret_value == ESP_FAIL) {
            if (result != nullptr) {
                ESP_LOGW(TAG, "AFE fetch failed: %d", result->ret_value);
            }
            continue;
        }

        EventBits_t bits = xEventGroupGetBits(event_group_);
        if (bits & kWakeWordEnabled) {
            HandleWakeWordResult(result);
        }
        if (kUseAfeForVoiceProcessing && (bits & kVoiceProcessingEnabled)) {
            HandleVoiceResult(result);
        }
    }
}

void AfeAudioEngine::HandleWakeWordResult(const afe_fetch_result_t* result) {
    if (wake_detector_ == WakeDetector::kXiaozhiWake) {
        xiaozhi_wake_->FeedMono(result->data, result->data_size / sizeof(int16_t));
        return;
    }
    if (wake_detector_ == WakeDetector::kEspMultiNet) {
        esp_multinet_->FeedMono(result->data, result->data_size / sizeof(int16_t));
        return;
    }

#if CONFIG_SEND_WAKE_WORD_DATA
    wake_word_audio_cache_.Store(result->data, result->data_size / sizeof(int16_t));
#endif
    if (result->wakeup_state != WAKENET_DETECTED) {
        return;
    }

    int model_index = result->wakenet_model_index - 1;
    if (model_index < 0 || model_index >= static_cast<int>(wake_words_.size())) {
        ESP_LOGE(TAG, "Invalid WakeNet model index: %d", result->wakenet_model_index);
        return;
    }

    last_detected_wake_word_ = wake_words_[model_index];
    xEventGroupClearBits(event_group_, kWakeWordEnabled);
    // UpdateActiveState marks the AFE controls dirty; the next loop iteration
    // of ProcessingTask disables WakeNet via ApplyAfeControls.
    UpdateActiveState();
    if (wake_word_detected_callback_) {
        wake_word_detected_callback_(last_detected_wake_word_);
    }
}

void AfeAudioEngine::HandleVoiceResult(const afe_fetch_result_t* result) {
    if (output_reset_pending_.exchange(false)) {
        output_buffer_.clear();
    }
    if (vad_state_change_callback_) {
        if (result->vad_state == VAD_SPEECH && !is_speaking_) {
            is_speaking_ = true;
            vad_state_change_callback_(true);
        } else if (result->vad_state == VAD_SILENCE && is_speaking_) {
            is_speaking_ = false;
            vad_state_change_callback_(false);
        }
    }
    if (!output_callback_) {
        return;
    }

    size_t samples = result->data_size / sizeof(int16_t);
    output_buffer_.insert(output_buffer_.end(), result->data, result->data + samples);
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

void AfeAudioEngine::OutputRawAudio(const std::vector<int16_t>& data) {
    if (!output_callback_ || codec_ == nullptr) {
        return;
    }
    if (output_reset_pending_.exchange(false)) {
        output_buffer_.clear();
    }
    const size_t channels = codec_->input_channels();
    if (channels <= 1) {
        output_buffer_.insert(output_buffer_.end(), data.begin(), data.end());
    } else {
        for (size_t i = 0; i < data.size(); i += channels) {
            output_buffer_.push_back(data[i]);
        }
    }
    while (output_buffer_.size() >= static_cast<size_t>(frame_samples_)) {
        output_callback_(
            std::vector<int16_t>(output_buffer_.begin(), output_buffer_.begin() + frame_samples_));
        output_buffer_.erase(output_buffer_.begin(), output_buffer_.begin() + frame_samples_);
    }
}

void AfeAudioEngine::EncodeWakeWordData() {
    if (wake_detector_ == WakeDetector::kXiaozhiWake) {
        xiaozhi_wake_->EncodeWakeWordData();
        return;
    }
    if (wake_detector_ == WakeDetector::kEspMultiNet) {
        esp_multinet_->EncodeWakeWordData();
        return;
    }
    if (wake_detector_ != WakeDetector::kEspWakeNet) {
        return;
    }

#if CONFIG_SEND_WAKE_WORD_DATA
    {
        std::unique_lock<std::mutex> lock(wake_word_mutex_);
        wake_word_cv_.wait(lock, [this]() { return !wake_word_encode_task_running_; });
        wake_word_opus_.clear();
        wake_word_encoding_ = true;
    }

    if (wake_word_audio_cache_.Size() == 0) {
        std::lock_guard<std::mutex> lock(wake_word_mutex_);
        wake_word_opus_.emplace_back();
        wake_word_cv_.notify_all();
        return;
    }

    const size_t stack_size = 4096 * 6;
    if (wake_word_encode_task_stack_ == nullptr) {
        wake_word_encode_task_stack_ =
            static_cast<StackType_t*>(heap_caps_malloc(stack_size, MALLOC_CAP_SPIRAM));
    }
    if (wake_word_encode_task_buffer_ == nullptr) {
        wake_word_encode_task_buffer_ =
            static_cast<StaticTask_t*>(heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL));
    }
    if (wake_word_encode_task_stack_ == nullptr || wake_word_encode_task_buffer_ == nullptr) {
        ESP_LOGE(TAG, "Failed to allocate wake-word encode task memory");
        wake_word_audio_cache_.Clear();
        std::lock_guard<std::mutex> lock(wake_word_mutex_);
        wake_word_opus_.emplace_back();
        wake_word_cv_.notify_all();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(wake_word_mutex_);
        wake_word_encode_task_running_ = true;
    }

    wake_word_encode_task_ = xTaskCreateStatic(
        [](void* arg) {
            auto* engine = static_cast<AfeAudioEngine*>(arg);
            {
                // Destroy stack-local RAII buffers before vTaskDelete skips stack unwinding.
                auto start_time = esp_timer_get_time();
                esp_opus_enc_config_t opus_enc_cfg = AS_OPUS_ENC_CONFIG();
                void* encoder_handle = nullptr;
                auto ret = esp_opus_enc_open(&opus_enc_cfg, sizeof(esp_opus_enc_config_t),
                                             &encoder_handle);
                if (encoder_handle != nullptr) {
                    int frame_size = 0;
                    int outbuf_size = 0;
                    esp_opus_enc_get_frame_size(encoder_handle, &frame_size, &outbuf_size);
                    frame_size /= sizeof(int16_t);
                    int packets = 0;
                    std::vector<int16_t> input(frame_size);
                    esp_audio_enc_in_frame_t in = {};
                    esp_audio_enc_out_frame_t out = {};

                    const size_t cached_samples = engine->wake_word_audio_cache_.Size();
                    for (size_t offset = 0;
                         offset + static_cast<size_t>(frame_size) <= cached_samples;
                         offset += frame_size) {
                        if (engine->wake_word_audio_cache_.Read(offset, input.data(), frame_size) !=
                            static_cast<size_t>(frame_size)) {
                            break;
                        }
                        std::vector<uint8_t> opus_buf(outbuf_size);
                        in.buffer = reinterpret_cast<uint8_t*>(input.data());
                        in.len = frame_size * sizeof(int16_t);
                        out.buffer = opus_buf.data();
                        out.len = outbuf_size;
                        out.encoded_bytes = 0;
                        ret = esp_opus_enc_process(encoder_handle, &in, &out);
                        if (ret == ESP_AUDIO_ERR_OK) {
                            std::lock_guard<std::mutex> lock(engine->wake_word_mutex_);
                            engine->wake_word_opus_.emplace_back(
                                opus_buf.data(), opus_buf.data() + out.encoded_bytes);
                            engine->wake_word_cv_.notify_all();
                            ++packets;
                        } else {
                            ESP_LOGE(TAG, "Failed to encode wake-word audio: %d", ret);
                        }
                    }

                    engine->wake_word_audio_cache_.Clear();
                    esp_opus_enc_close(encoder_handle);
                    ESP_LOGI(TAG, "Encoded wake word into %d packets in %ld ms", packets,
                             static_cast<long>((esp_timer_get_time() - start_time) / 1000));
                } else {
                    ESP_LOGE(TAG, "Failed to create wake-word encoder: %d", ret);
                    engine->wake_word_audio_cache_.Clear();
                }
            }
            {
                std::lock_guard<std::mutex> lock(engine->wake_word_mutex_);
                engine->wake_word_opus_.emplace_back();
                engine->wake_word_encode_task_running_ = false;
                engine->wake_word_cv_.notify_all();
            }
            vTaskDelete(nullptr);
        },
        "encode_wake_word", stack_size, this, 2, wake_word_encode_task_stack_,
        wake_word_encode_task_buffer_);
    if (wake_word_encode_task_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create wake-word encode task");
        wake_word_audio_cache_.Clear();
        std::lock_guard<std::mutex> lock(wake_word_mutex_);
        wake_word_encode_task_running_ = false;
        wake_word_opus_.emplace_back();
        wake_word_cv_.notify_all();
    }
#endif
}

bool AfeAudioEngine::GetWakeWordOpus(std::vector<uint8_t>& opus) {
    if (wake_detector_ == WakeDetector::kXiaozhiWake) {
        return xiaozhi_wake_->GetWakeWordOpus(opus);
    }
    if (wake_detector_ == WakeDetector::kEspMultiNet) {
        return esp_multinet_->GetWakeWordOpus(opus);
    }
    if (wake_detector_ != WakeDetector::kEspWakeNet) {
        return false;
    }
#if CONFIG_SEND_WAKE_WORD_DATA
    std::unique_lock<std::mutex> lock(wake_word_mutex_);
    wake_word_cv_.wait(lock, [this]() { return !wake_word_opus_.empty() || !wake_word_encoding_; });
    if (wake_word_opus_.empty()) {
        return false;
    }
    opus.swap(wake_word_opus_.front());
    wake_word_opus_.pop_front();
    if (opus.empty()) {
        wake_word_encoding_ = false;
        return false;
    }
    return true;
#else
    (void)opus;
    return false;
#endif
}
