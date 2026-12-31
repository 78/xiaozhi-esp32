#ifndef XIAOZHI_WAKE_H
#define XIAOZHI_WAKE_H

#include <esp_heap_caps.h>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "voice_command.h"
#include "wake_word.h"
#if CONFIG_SEND_WAKE_WORD_DATA
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <condition_variable>
#include <deque>

#include "wake_word_audio_cache.h"
#endif

extern "C" {
#include "xz_wake.h"
}

class XiaozhiWake : public WakeWord {
public:
    struct KeywordSpec {
        std::string text;
        std::vector<uint16_t> tokens;
        std::vector<std::vector<uint16_t>> alt_tokens;
        float threshold = -100.0f;
        float sensitivity_offset = 0.0f;
    };

    struct AssetsConfig {
        const void* model_blob = nullptr;
        size_t model_size = 0;
        std::vector<KeywordSpec> keywords;
        xz_wake_config_t wake_cfg = {};
        bool has_cross_head_alpha = false;
    };

    XiaozhiWake();
    ~XiaozhiWake() override;

    // Lightweight probe that reads assets index.json without allocating XiaozhiWake (~6.5 KB).
    static bool ParseAssetsConfig(AssetsConfig& out);

    bool Initialize(AudioCodec* codec, srmodel_list_t* models_list) override;
    bool InitializeWithConfig(AudioCodec* codec, const AssetsConfig& config);
    void Feed(const std::vector<int16_t>& data) override;
    void FeedMono(const int16_t* data, size_t samples);
    void OnWakeWordDetected(std::function<void(const std::string& wake_word)> callback) override;
    void OnVoiceCommandDetected(std::function<void(const std::string& name)> callback);
    void SetVoiceCommands(const std::vector<VoiceCommandSpec>& commands);
    bool SetVoiceCommandEnabled(const std::string& name, bool enabled);
    void SetLocalCommandsActive(bool active);
    void Start() override;
    void Stop() override;
    size_t GetFeedSize() override;
    void EncodeWakeWordData() override;
    bool GetWakeWordOpus(std::vector<uint8_t>& opus) override;
    const std::string& GetLastDetectedWakeWord() const override { return last_detected_wake_word_; }
    std::vector<std::string> GetWakeWords() const override;

private:
    struct HeapCapsDeleter {
        void operator()(void* ptr) const {
            if (ptr != nullptr) {
                heap_caps_free(ptr);
            }
        }
    };

    struct KeywordSlot {
        bool is_local_command = false;
        bool user_enabled = true;
        std::unique_ptr<uint8_t, HeapCapsDeleter> storage;
        xz_wake_keyword_t* kw = nullptr;
    };

    static constexpr uint8_t kKeywordFlagLocalCommand = 1;

    AudioCodec* codec_ = nullptr;
    void* psram_weights_ = nullptr;  // On PSRAM boards, copy aligned weights for faster inference
    void* arena_buf_ = nullptr;      // Single 16-byte aligned internal SRAM arena (8-20 KB)
    xz_wake_t wake_ = {};
    bool initialized_ = false;
    bool local_commands_active_ = false;

    std::vector<KeywordSlot> slots_;
    std::vector<xz_wake_keyword_t*> kw_ptrs_;
    std::atomic<bool> running_{false};
    uint32_t last_suppressed_log_ms_ = 0;
    mutable std::mutex mutex_;
    std::string last_detected_wake_word_;
    std::function<void(const std::string&)> wake_word_detected_callback_;
    std::function<void(const std::string&)> voice_command_detected_callback_;

#if CONFIG_SEND_WAKE_WORD_DATA
    WakeWordAudioCache wake_word_audio_cache_;
    std::deque<std::vector<uint8_t>> wake_word_opus_;
    std::mutex wake_word_mutex_;
    std::condition_variable wake_word_cv_;
    bool wake_word_encoding_ = false;
    bool wake_word_encode_task_running_ = false;
    TaskHandle_t wake_word_encode_task_ = nullptr;
    StaticTask_t* wake_word_encode_task_buffer_ = nullptr;
    StackType_t* wake_word_encode_task_stack_ = nullptr;
#endif

    void FreeBuffersLocked();
    bool AppendKeywordSlotLocked(const std::string& label, const uint16_t* tokens, int n_tokens,
                                 const uint16_t* alt_toks, const uint8_t* alt_cnts, int max_alts,
                                 float custom_threshold, float sensitivity_offset,
                                 bool is_local_command, bool user_enabled, size_t* out_bytes);
    void SyncKeywordsToDecoderLocked();
    void FeedSamples(const int16_t* data, size_t samples, bool mono);
};

#endif
