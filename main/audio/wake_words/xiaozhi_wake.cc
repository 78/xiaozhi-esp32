#include "xiaozhi_wake.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <cJSON.h>
#if CONFIG_SEND_WAKE_WORD_DATA
#include <esp_timer.h>
#endif
#include <cstring>

#include "assets.h"
#include "audio_service.h"

#define TAG "XiaozhiWake"

XiaozhiWake::XiaozhiWake() {
    xz_wake_config_t cfg;
    xz_wake_default_config(&cfg);
    wake_.min_pcm_peak = cfg.min_pcm_peak;
    xz_wake_decoder_init(&wake_.decoder, &cfg.decoder);
}

XiaozhiWake::~XiaozhiWake() {
    Stop();
#if CONFIG_SEND_WAKE_WORD_DATA
    {
        std::unique_lock<std::mutex> lock(wake_word_mutex_);
        wake_word_cv_.wait(lock, [this]() { return !wake_word_encode_task_running_; });
    }
    if (wake_word_encode_task_stack_ != nullptr) {
        heap_caps_free(wake_word_encode_task_stack_);
        wake_word_encode_task_stack_ = nullptr;
    }
    if (wake_word_encode_task_buffer_ != nullptr) {
        heap_caps_free(wake_word_encode_task_buffer_);
        wake_word_encode_task_buffer_ = nullptr;
    }
#endif
    std::lock_guard<std::mutex> lock(mutex_);
    FreeBuffersLocked();
}

void XiaozhiWake::FreeBuffersLocked() {
    if (arena_buf_ != nullptr) {
        heap_caps_free(arena_buf_);
        arena_buf_ = nullptr;
    }
    if (psram_weights_ != nullptr) {
        heap_caps_free(psram_weights_);
        psram_weights_ = nullptr;
    }
}

bool XiaozhiWake::ParseAssetsConfig(AssetsConfig& out) {
    out = AssetsConfig{};
    auto& assets = Assets::GetInstance();
    void* ptr = nullptr;
    size_t size = 0;
    if (!assets.GetAssetData("index.json", ptr, size)) {
        return false;
    }
    cJSON* root = cJSON_ParseWithLength(static_cast<const char*>(ptr), size);
    if (root == nullptr) {
        return false;
    }
    cJSON* xz = cJSON_GetObjectItem(root, "xiaozhi_wake");
    if (!cJSON_IsObject(xz)) {
        xz = cJSON_GetObjectItem(root, "xz_kws");
    }
    if (!cJSON_IsObject(xz)) {
        cJSON_Delete(root);
        return false;
    }

    cJSON* model_item = cJSON_GetObjectItem(xz, "model");
    if (!cJSON_IsString(model_item)) {
        cJSON_Delete(root);
        return false;
    }
    void* mptr = nullptr;
    size_t msize = 0;
    if (!assets.GetAssetData(model_item->valuestring, mptr, msize)) {
        ESP_LOGE(TAG, "Asset model '%s' not found", model_item->valuestring);
        cJSON_Delete(root);
        return false;
    }
    out.model_blob = mptr;
    out.model_size = msize;

    // Start from component-calibrated defaults; only expose user-level tuning overrides.
    xz_wake_default_config(&out.wake_cfg);
    auto& dcfg = out.wake_cfg.decoder;
    if (cJSON* v = cJSON_GetObjectItem(xz, "sensitivity_offset"); cJSON_IsNumber(v)) {
        dcfg.sensitivity_offset = static_cast<float>(v->valuedouble);
    }
    if (cJSON* v = cJSON_GetObjectItem(xz, "min_pcm_peak"); cJSON_IsNumber(v)) {
        out.wake_cfg.min_pcm_peak = (v->valueint > 0) ? v->valueint : 0;
    }
    if (cJSON* v = cJSON_GetObjectItem(xz, "cross_head_alpha"); cJSON_IsNumber(v)) {
        dcfg.cross_head_alpha = static_cast<float>(v->valuedouble);
        out.has_cross_head_alpha = true;
    }
    if (cJSON* v = cJSON_GetObjectItem(xz, "enable_fuzzy"); cJSON_IsBool(v)) {
        dcfg.enable_fuzzy = cJSON_IsTrue(v) ? 1 : 0;
    }
    if (cJSON* v = cJSON_GetObjectItem(xz, "language_mode"); cJSON_IsString(v)) {
        if (strcmp(v->valuestring, "zh") == 0 || strcmp(v->valuestring, "zh_only") == 0) {
            dcfg.active_head_mask = (1u << 0);
        } else if (strcmp(v->valuestring, "en") == 0 || strcmp(v->valuestring, "en_only") == 0) {
            dcfg.active_head_mask = (1u << 1);
        } else if (strcmp(v->valuestring, "bilingual") == 0) {
            dcfg.active_head_mask = (1u << 0) | (1u << 1);
        } else {
            dcfg.active_head_mask = 0;
        }
    }

    cJSON* kws = cJSON_GetObjectItem(xz, "keywords");
    if (cJSON_IsArray(kws)) {
        int n = cJSON_GetArraySize(kws);
        for (int i = 0; i < n; ++i) {
            cJSON* kw = cJSON_GetArrayItem(kws, i);
            cJSON* text = cJSON_GetObjectItem(kw, "text");
            cJSON* toks = cJSON_GetObjectItem(kw, "tokens");
            if (!cJSON_IsString(text) || !cJSON_IsArray(toks)) {
                continue;
            }
            if (cJSON* en = cJSON_GetObjectItem(kw, "enabled");
                cJSON_IsBool(en) && !cJSON_IsTrue(en)) {
                continue;
            }
            KeywordSpec spec;
            spec.text = text->valuestring;
            if (cJSON* thr = cJSON_GetObjectItem(kw, "threshold"); cJSON_IsNumber(thr)) {
                spec.threshold = static_cast<float>(thr->valuedouble);
            }
            int nt = cJSON_GetArraySize(toks);
            for (int j = 0; j < nt; ++j) {
                cJSON* tid = cJSON_GetArrayItem(toks, j);
                if (cJSON_IsNumber(tid)) {
                    spec.tokens.push_back(static_cast<uint16_t>(tid->valueint));
                }
            }
            if (cJSON* alts = cJSON_GetObjectItem(kw, "alt_tokens"); cJSON_IsArray(alts)) {
                int na = cJSON_GetArraySize(alts);
                spec.alt_tokens.resize(spec.tokens.size());
                for (int j = 0; j < na && j < static_cast<int>(spec.tokens.size()); ++j) {
                    cJSON* row = cJSON_GetArrayItem(alts, j);
                    if (cJSON_IsArray(row)) {
                        int nr = cJSON_GetArraySize(row);
                        for (int r = 0; r < nr; ++r) {
                            cJSON* aid = cJSON_GetArrayItem(row, r);
                            if (cJSON_IsNumber(aid)) {
                                spec.alt_tokens[j].push_back(static_cast<uint16_t>(aid->valueint));
                            }
                        }
                    }
                }
            }
            if (!spec.tokens.empty()) {
                out.keywords.push_back(std::move(spec));
            }
        }
    }

    cJSON_Delete(root);
    return !out.keywords.empty();
}

bool XiaozhiWake::InitializeWithConfig(AudioCodec* codec, const AssetsConfig& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    codec_ = codec;
    initialized_ = false;
    wake_words_.clear();
    FreeBuffersLocked();

    const void* active_blob = config.model_blob;
#if CONFIG_SPIRAM
    psram_weights_ =
        heap_caps_aligned_alloc(16, config.model_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (psram_weights_ != nullptr) {
        memcpy(psram_weights_, config.model_blob, config.model_size);
        active_blob = psram_weights_;
        ESP_LOGI(TAG, "Cached %.1f KB .xzwk weights in PSRAM", config.model_size / 1024.0f);
    }
#endif

    size_t arena_sz = xz_wake_net_required_arena(active_blob, config.model_size);
    if (arena_sz == 0) {
        ESP_LOGE(TAG, "Invalid .xzwk model blob (%u bytes)", (unsigned)config.model_size);
        FreeBuffersLocked();
        return false;
    }
    arena_buf_ = heap_caps_aligned_alloc(16, arena_sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (arena_buf_ == nullptr) {
        ESP_LOGE(TAG, "Failed to allocate %u bytes internal SRAM arena", (unsigned)arena_sz);
        FreeBuffersLocked();
        return false;
    }

    // Apply tiny-tier acoustic defaults automatically when loading a tiny model (ch < 96).
    xz_wake_config_t eff_cfg = config.wake_cfg;
    const auto* raw_hdr = static_cast<const xz_wake_model_header_t*>(active_blob);
    if (config.model_size >= sizeof(xz_wake_model_header_t) && raw_hdr->ch < 96) {
        eff_cfg.decoder.en_min_token_floor = -6.2f;
        if (!config.has_cross_head_alpha) {
            eff_cfg.decoder.cross_head_alpha = 0.35f;
        }
    }

    if (xz_wake_init(&wake_, active_blob, config.model_size, arena_buf_, arena_sz, &eff_cfg) != 0) {
        ESP_LOGE(TAG, "xz_wake_init failed");
        FreeBuffersLocked();
        return false;
    }

    xz_wake_clear_keywords(&wake_);
    for (const auto& kw : config.keywords) {
        const int id = static_cast<int>(wake_words_.size());
        const int nt = static_cast<int>(kw.tokens.size());
        int rc = -1;
        if (!kw.alt_tokens.empty()) {
            uint16_t alt_buf[XZ_WAKE_MAX_KW_TOKENS * XZ_WAKE_MAX_ALT_TOKENS] = {};
            uint8_t alt_cnt[XZ_WAKE_MAX_KW_TOKENS] = {};
            for (int j = 0;
                 j < nt && j < XZ_WAKE_MAX_KW_TOKENS && j < static_cast<int>(kw.alt_tokens.size());
                 ++j) {
                int c = 0;
                for (uint16_t aid : kw.alt_tokens[j]) {
                    if (c < XZ_WAKE_MAX_ALT_TOKENS) {
                        alt_buf[j * XZ_WAKE_MAX_ALT_TOKENS + c++] = aid;
                    }
                }
                alt_cnt[j] = static_cast<uint8_t>(c);
            }
            rc = xz_wake_add_keyword_u16(&wake_, id, kw.text.c_str(), kw.tokens.data(), nt, alt_buf,
                                         alt_cnt, XZ_WAKE_MAX_ALT_TOKENS, kw.threshold);
        } else {
            rc = xz_wake_add_keyword_u16(&wake_, id, kw.text.c_str(), kw.tokens.data(), nt, nullptr,
                                         nullptr, 0, kw.threshold);
        }
        if (rc < 0) {
            ESP_LOGW(TAG, "Skipped invalid keyword '%s' (n_tokens=%d)", kw.text.c_str(), nt);
            continue;
        }
        wake_words_.push_back(kw.text);
    }

    if (wake_words_.empty()) {
        ESP_LOGE(TAG, "No valid keywords could be registered for XiaozhiWake");
        FreeBuffersLocked();
        return false;
    }

#if CONFIG_SEND_WAKE_WORD_DATA
    if (!wake_word_audio_cache_.Initialize(16000 * 2)) {
        ESP_LOGW(TAG, "Wake-word audio upload disabled: PSRAM cache allocation failed");
    }
#endif

    initialized_ = true;
    const xz_wake_model_header_t* hdr = xz_wake_model_header(&wake_);
    ESP_LOGI(TAG,
             "XiaozhiWake ready (v%d.%d.%d): %.1f KB model (ch=%u, blocks=%u), %.2f KB arena, "
             "%u keywords (sens=%.2f, cross_alpha=%.2f, min_peak=%ld)",
             XZ_WAKE_VERSION_MAJOR, XZ_WAKE_VERSION_MINOR, XZ_WAKE_VERSION_PATCH,
             config.model_size / 1024.0f, (unsigned)hdr->ch, (unsigned)hdr->num_blocks,
             arena_sz / 1024.0f, (unsigned)wake_words_.size(), wake_.decoder.cfg.sensitivity_offset,
             wake_.decoder.cfg.cross_head_alpha, static_cast<long>(wake_.min_pcm_peak));
    return true;
}

bool XiaozhiWake::Initialize(AudioCodec* codec, srmodel_list_t* models_list) {
    (void)models_list;
    AssetsConfig config;
    if (!ParseAssetsConfig(config)) {
        return false;
    }
    return InitializeWithConfig(codec, config);
}

void XiaozhiWake::OnWakeWordDetected(std::function<void(const std::string& wake_word)> callback) {
    wake_word_detected_callback_ = std::move(callback);
}

std::vector<std::string> XiaozhiWake::GetWakeWords() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> words;
    const uint8_t forced_mask = wake_.decoder.cfg.active_head_mask;
    for (size_t i = 0; i < wake_words_.size(); ++i) {
        if (wake_words_[i].empty())
            continue;
        if (forced_mask != 0 && static_cast<int>(i) < wake_.decoder.num_keywords &&
            (wake_.decoder.keywords[i].head_mask & ~forced_mask) != 0) {
            continue;
        }
        words.push_back(wake_words_[i]);
    }
    return words;
}

void XiaozhiWake::Start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) {
        xz_wake_reset(&wake_);
    }
    running_ = true;
}

void XiaozhiWake::Stop() {
    running_ = false;
    std::lock_guard<std::mutex> lock(mutex_);
}

void XiaozhiWake::Feed(const std::vector<int16_t>& data) {
    FeedSamples(data.data(), data.size(), false);
}

void XiaozhiWake::FeedMono(const int16_t* data, size_t samples) {
    FeedSamples(data, samples, true);
}

void XiaozhiWake::FeedSamples(const int16_t* data, size_t samples, bool mono) {
    if (!initialized_ || data == nullptr || samples == 0)
        return;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_)
        return;

    int channels =
        (!mono && codec_ != nullptr && codec_->input_channels() > 1) ? codec_->input_channels() : 1;
#if CONFIG_SEND_WAKE_WORD_DATA
    if (channels == 1) {
        wake_word_audio_cache_.Store(data, samples);
    } else {
        int16_t tmp[XZ_WAKE_FBANK_FRAME_SHIFT];
        size_t n_frames = samples / static_cast<size_t>(channels);
        size_t pos = 0;
        while (pos < n_frames) {
            size_t chunk = n_frames - pos;
            if (chunk > XZ_WAKE_FBANK_FRAME_SHIFT)
                chunk = XZ_WAKE_FBANK_FRAME_SHIFT;
            for (size_t i = 0; i < chunk; ++i) {
                tmp[i] = data[(pos + i) * static_cast<size_t>(channels)];
            }
            wake_word_audio_cache_.Store(tmp, chunk);
            pos += chunk;
        }
    }
#endif

    xz_wake_result_t res;
    int hit = (channels == 1) ? xz_wake_feed(&wake_, data, samples, &res)
                              : xz_wake_feed_interleaved(&wake_, data, samples, channels, 0, &res);
    if (res.suppressed_quiet && res.keyword_id >= 0) {
        uint32_t now_ms = esp_log_timestamp();
        if (now_ms - last_suppressed_log_ms_ >= 2000) {
            last_suppressed_log_ms_ = now_ms;
            ESP_LOGI(TAG, "Suppressed low-energy trigger '%s' (llr=%.3f, peak=%ld < %ld)",
                     res.label ? res.label : "", res.score, static_cast<long>(res.pcm_peak),
                     static_cast<long>(wake_.min_pcm_peak));
        }
    }
    if (hit > 0 && res.keyword_id >= 0 && res.keyword_id < static_cast<int>(wake_words_.size())) {
        last_detected_wake_word_ = wake_words_[res.keyword_id];
        ESP_LOGI(TAG, "Detected: %s (llr=%.3f, peak=%ld, dur=%d, nb=%d, worst=%.2f)",
                 last_detected_wake_word_.c_str(), res.score, static_cast<long>(res.pcm_peak),
                 res.dur_frames, res.active_nb, res.worst_token_lp);
        running_ = false;
        if (wake_word_detected_callback_) {
            wake_word_detected_callback_(last_detected_wake_word_);
        }
    }
}

size_t XiaozhiWake::GetFeedSize() { return 640; /* 40 ms @ 16 kHz */ }

void XiaozhiWake::EncodeWakeWordData() {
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
            auto* self = static_cast<XiaozhiWake*>(arg);
            auto start_time = esp_timer_get_time();
            esp_opus_enc_config_t opus_enc_cfg = AS_OPUS_ENC_CONFIG();
            void* encoder_handle = nullptr;
            auto ret =
                esp_opus_enc_open(&opus_enc_cfg, sizeof(esp_opus_enc_config_t), &encoder_handle);
            if (encoder_handle == nullptr) {
                ESP_LOGE(TAG, "Failed to create wake-word Opus encoder: %d", ret);
                self->wake_word_audio_cache_.Clear();
                {
                    std::lock_guard<std::mutex> lock(self->wake_word_mutex_);
                    self->wake_word_opus_.emplace_back();
                    self->wake_word_encode_task_running_ = false;
                    self->wake_word_cv_.notify_all();
                }
                vTaskDelete(nullptr);
                return;
            }

            int frame_size = 0;
            int outbuf_size = 0;
            esp_opus_enc_get_frame_size(encoder_handle, &frame_size, &outbuf_size);
            frame_size /= sizeof(int16_t);
            int packets = 0;
            std::vector<int16_t> input(frame_size);
            esp_audio_enc_in_frame_t in = {};
            esp_audio_enc_out_frame_t out = {};

            const size_t cached_samples = self->wake_word_audio_cache_.Size();
            for (size_t offset = 0; offset + static_cast<size_t>(frame_size) <= cached_samples;
                 offset += frame_size) {
                if (self->wake_word_audio_cache_.Read(offset, input.data(), frame_size) !=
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
                    std::lock_guard<std::mutex> lock(self->wake_word_mutex_);
                    self->wake_word_opus_.emplace_back(opus_buf.data(),
                                                       opus_buf.data() + out.encoded_bytes);
                    self->wake_word_cv_.notify_all();
                    ++packets;
                } else {
                    ESP_LOGE(TAG, "Failed to encode wake-word audio: %d", ret);
                }
            }

            self->wake_word_audio_cache_.Clear();
            esp_opus_enc_close(encoder_handle);
            ESP_LOGI(TAG, "Encoded wake word into %d Opus packets in %ld ms", packets,
                     static_cast<long>((esp_timer_get_time() - start_time) / 1000));
            {
                std::lock_guard<std::mutex> lock(self->wake_word_mutex_);
                self->wake_word_opus_.emplace_back();
                self->wake_word_encode_task_running_ = false;
                self->wake_word_cv_.notify_all();
            }
            vTaskDelete(nullptr);
        },
        "encode_xz_wake", stack_size, this, 2, wake_word_encode_task_stack_,
        wake_word_encode_task_buffer_);
#endif
}

bool XiaozhiWake::GetWakeWordOpus(std::vector<uint8_t>& opus) {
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
