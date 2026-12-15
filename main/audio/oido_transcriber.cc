#include "oido_transcriber.h"

#include <algorithm>

#include <esp_heap_caps.h>
#include <esp_log.h>

#include "oido.h"
#include "oido_esp.h"

#define TAG "OidoTranscriber"

namespace {
constexpr size_t kRingBytes = 16000 * 2 * 4;  // 4 s of 16 kHz mono PCM, in PSRAM
constexpr uint32_t kTaskStackSize = 16 * 1024;
constexpr size_t kKeepInternalRam =
    160 * 1024;                 // recognizer buffers use internal RAM only above this
constexpr int kFlushMs = 1500;  // silence fed after Stop() to end the utterance
}  // namespace

bool OidoTranscriber::Initialize() {
    size_t model_len = 0, lm_len = 0;
    const void* model = oido_map_partition("oido_model", &model_len);
    const void* lm = oido_map_partition("oido_lm", &lm_len);
    if (model == nullptr) {
        ESP_LOGW(TAG, "No Oido model in partition 'oido_model'; local transcript disabled");
        return false;
    }

    oido_esp_alloc_init(kKeepInternalRam);
    oido_cfg_t cfg;
    oido_default_cfg(&cfg);
    cfg.model = model;
    cfg.model_len = model_len;
    cfg.lm = lm;
    cfg.lm_len = lm != nullptr ? lm_len : 0;
    recognizer_ = oido_create(&cfg);
    if (recognizer_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create the Oido recognizer");
        return false;
    }

    ring_ = xStreamBufferCreateWithCaps(kRingBytes, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    task_stack_ = static_cast<StackType_t*>(heap_caps_malloc(kTaskStackSize, MALLOC_CAP_SPIRAM));
    task_buffer_ = static_cast<StaticTask_t*>(
        heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (ring_ == nullptr || task_stack_ == nullptr || task_buffer_ == nullptr) {
        ESP_LOGE(TAG, "Failed to allocate the transcriber's buffers");
        return false;
    }
    task_ = xTaskCreateStatic(
        [](void* arg) {
            static_cast<OidoTranscriber*>(arg)->Task();
            vTaskDelete(nullptr);
        },
        "oido_asr", kTaskStackSize, this, 1, task_stack_, task_buffer_);
    if (task_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create the transcriber task");
        return false;
    }
    ESP_LOGI(TAG, "Ready: model %u KB, language model %u KB, %u KB allocated",
             (unsigned)(model_len >> 10), (unsigned)(lm_len >> 10),
             (unsigned)(oido_memory(recognizer_) >> 10));
    return true;
}

void OidoTranscriber::OnTranscript(std::function<void(const std::string& text)> callback) {
    on_transcript_ = callback;
}

void OidoTranscriber::Start() {
    if (task_ == nullptr) {
        return;
    }
    active_ = true;
    xTaskNotifyGive(task_);
}

void OidoTranscriber::Stop() { active_ = false; }

void OidoTranscriber::Feed(const std::vector<int16_t>& pcm) {
    if (!active_ || ring_ == nullptr) {
        return;
    }
    // A full ring drops audio rather than delaying the audio input task.
    xStreamBufferSend(ring_, pcm.data(), pcm.size() * sizeof(int16_t), 0);
}

void OidoTranscriber::Drain() {
    int16_t discard[256];
    while (xStreamBufferReceive(ring_, discard, sizeof(discard), 0) > 0) {
    }
}

void OidoTranscriber::Task() {
    static int16_t buffer[1600];  // 100 ms
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // One utterance after another while voice processing is on; after Stop(), silence ends
        // the utterance in progress.
        while (true) {
            oido_start(recognizer_);
            oido_state_t state = OIDO_WAITING;
            int flushed_ms = 0;
            while (state != OIDO_DONE) {
                size_t got =
                    xStreamBufferReceive(ring_, buffer, sizeof(buffer), pdMS_TO_TICKS(100));
                if (got > 0) {
                    state = oido_feed(recognizer_, buffer, got / sizeof(int16_t));
                } else if (!active_) {
                    if (state == OIDO_WAITING || flushed_ms >= kFlushMs) {
                        break;
                    }
                    std::fill(std::begin(buffer), std::end(buffer), 0);
                    state = oido_feed(recognizer_, buffer, 1600);
                    flushed_ms += 100;
                }
            }
            if (state == OIDO_DONE || flushed_ms > 0) {
                std::string text = oido_text(recognizer_);
                oido_stats_t stats;
                oido_stats(recognizer_, &stats);
                ESP_LOGI(TAG, "%.2f s of speech, %.0f ms of compute", stats.audio_s,
                         stats.compute_ms);
                if (!text.empty() && on_transcript_) {
                    on_transcript_(text);
                }
            }
            if (!active_) {
                break;
            }
        }
        Drain();
    }
}
