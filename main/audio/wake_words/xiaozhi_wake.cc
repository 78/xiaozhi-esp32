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
#include "runtime/bundle/bundle.h"
#include "settings.h"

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
    xz_wake_deinit(&wake_);
    kw_ptrs_.clear();
    slots_.clear();
    if (arena_buf_ != nullptr) {
        heap_caps_free(arena_buf_);
        arena_buf_ = nullptr;
    }
    if (psram_weights_ != nullptr) {
        heap_caps_free(psram_weights_);
        psram_weights_ = nullptr;
    }
}

static uint8_t* AllocKeywordStorage(size_t bytes) {
#if CONFIG_SPIRAM
    void* ptr = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ptr != nullptr) {
        return static_cast<uint8_t*>(ptr);
    }
#endif
    return static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
}

bool XiaozhiWake::AppendKeywordSlotLocked(const std::string& label, const uint16_t* tokens,
                                          int n_tokens, const uint16_t* alt_toks,
                                          const uint8_t* alt_cnts, int max_alts,
                                          float custom_threshold, float sensitivity_offset,
                                          bool is_local_command, bool user_enabled,
                                          size_t* out_bytes) {
    if (tokens == nullptr || n_tokens <= 0 || n_tokens > XZ_WAKE_MAX_KW_TOKENS) {
        return false;
    }

    int total_alts = 0;
    for (int i = 0; i < n_tokens; ++i) {
        const uint16_t tok = tokens[i];
        int cnt = 1;
        if (wake_.decoder.cfg.enable_fuzzy && alt_toks != nullptr && alt_cnts != nullptr &&
            max_alts > 0) {
            const int na = alt_cnts[i];
            for (int a = 0; a < na && cnt < XZ_WAKE_MAX_ALT_TOKENS; ++a) {
                const uint16_t other = alt_toks[i * max_alts + a];
                if (other != 0 && other != tok) {
                    ++cnt;
                }
            }
        }
        total_alts += cnt;
    }

    const size_t req = xz_wake_keyword_required_bytes(
        n_tokens, total_alts, wake_.decoder.cfg.decode_mode, label.size() + 1);
    if (req == 0) {
        return false;
    }

    std::unique_ptr<uint8_t, HeapCapsDeleter> storage(AllocKeywordStorage(req));
    if (!storage) {
        ESP_LOGE(TAG, "Failed to allocate %u bytes for keyword '%s'", static_cast<unsigned>(req),
                 label.c_str());
        return false;
    }

    const int id = static_cast<int>(slots_.size());
    xz_wake_keyword_t* kw =
        xz_wake_keyword_init(&wake_.decoder, storage.get(), req, id, label.c_str(), 1, tokens,
                             n_tokens, alt_toks, alt_cnts, max_alts, custom_threshold);
    if (kw == nullptr) {
        return false;
    }

    kw->sensitivity_offset = sensitivity_offset;
    kw->flags = is_local_command ? kKeywordFlagLocalCommand : 0;
    kw->enabled = (is_local_command ? (user_enabled && local_commands_active_) : true) ? 1 : 0;

    KeywordSlot slot;
    slot.is_local_command = is_local_command;
    slot.user_enabled = user_enabled;
    slot.storage = std::move(storage);
    slot.kw = kw;
    slots_.push_back(std::move(slot));
    if (out_bytes != nullptr) {
        *out_bytes += req;
    }
    return true;
}

void XiaozhiWake::SyncKeywordsToDecoderLocked() {
    kw_ptrs_.resize(slots_.size());
    for (size_t i = 0; i < slots_.size(); ++i) {
        slots_[i].kw->id = static_cast<int>(i);
        kw_ptrs_[i] = slots_[i].kw;
    }
    xz_wake_set_keywords(&wake_, kw_ptrs_.empty() ? nullptr : kw_ptrs_.data(),
                         static_cast<int>(kw_ptrs_.size()));
}

namespace {

void ApplyWakeJsonConfig(const cJSON* cfg, XiaozhiWake::AssetsConfig& out,
                         bool replace_keywords_if_present) {
    if (!cJSON_IsObject(cfg)) {
        return;
    }
    auto& dcfg = out.wake_cfg.decoder;
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "sensitivity_offset");
        cJSON_IsNumber(v)) {
        dcfg.sensitivity_offset = static_cast<float>(v->valuedouble);
    }
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "min_pcm_peak"); cJSON_IsNumber(v)) {
        out.wake_cfg.min_pcm_peak = (v->valueint > 0) ? v->valueint : 0;
    }
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "cooldown_frames");
        cJSON_IsNumber(v) && v->valueint >= 0) {
        dcfg.cooldown_frames = v->valueint;
    }
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "prefix_defer_frames");
        cJSON_IsNumber(v) && v->valueint >= 0) {
        dcfg.prefix_defer_frames = v->valueint;
    }
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "cross_head_alpha");
        cJSON_IsNumber(v)) {
        dcfg.cross_head_alpha = static_cast<float>(v->valuedouble);
        out.has_cross_head_alpha = true;
    }
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "enable_fuzzy"); cJSON_IsBool(v)) {
        dcfg.enable_fuzzy = cJSON_IsTrue(v) ? 1 : 0;
    }
    if (const cJSON* v = cJSON_GetObjectItemCaseSensitive(cfg, "language_mode");
        cJSON_IsString(v)) {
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

    const cJSON* kws = cJSON_GetObjectItemCaseSensitive(cfg, "keywords");
    if (!cJSON_IsArray(kws)) {
        return;
    }
    std::vector<XiaozhiWake::KeywordSpec> parsed;
    const int n = cJSON_GetArraySize(kws);
    for (int i = 0; i < n; ++i) {
        const cJSON* kw = cJSON_GetArrayItem(kws, i);
        const cJSON* text = cJSON_GetObjectItemCaseSensitive(kw, "text");
        const cJSON* toks = cJSON_GetObjectItemCaseSensitive(kw, "tokens");
        const cJSON* pron = cJSON_GetObjectItemCaseSensitive(kw, "pronunciation");
        if (!cJSON_IsString(text) || (!cJSON_IsArray(toks) && !cJSON_IsString(pron))) {
            continue;
        }
        if (const cJSON* en = cJSON_GetObjectItemCaseSensitive(kw, "enabled");
            cJSON_IsBool(en) && !cJSON_IsTrue(en)) {
            continue;
        }
        XiaozhiWake::KeywordSpec spec;
        spec.text = text->valuestring;
        if (const cJSON* thr = cJSON_GetObjectItemCaseSensitive(kw, "threshold");
            cJSON_IsNumber(thr)) {
            spec.threshold = static_cast<float>(thr->valuedouble);
        }
        if (const cJSON* sens = cJSON_GetObjectItemCaseSensitive(kw, "sensitivity_offset");
            cJSON_IsNumber(sens)) {
            spec.sensitivity_offset = static_cast<float>(sens->valuedouble);
        }
        bool tokens_valid = true;
        if (cJSON_IsArray(toks)) {
            const int nt = cJSON_GetArraySize(toks);
            for (int j = 0; j < nt; ++j) {
                const cJSON* tid = cJSON_GetArrayItem(toks, j);
                if (!cJSON_IsNumber(tid) || tid->valueint < 0 ||
                    tid->valueint >= static_cast<int>(XZ_WAKE_MAX_VOCAB_SIZE)) {
                    ESP_LOGW(TAG, "Skipping keyword '%s': invalid token id at index %d",
                             spec.text.c_str(), j);
                    tokens_valid = false;
                    break;
                }
                spec.tokens.push_back(static_cast<uint16_t>(tid->valueint));
            }
        } else {
            uint16_t parsed_toks[XZ_WAKE_MAX_KW_TOKENS] = {};
            const int nt = xz_wake_parse_pronunciation(pron->valuestring, parsed_toks,
                                                       XZ_WAKE_MAX_KW_TOKENS);
            if (nt <= 0) {
                ESP_LOGW(TAG, "Skipping keyword '%s': invalid pronunciation '%s' (rc=%d)",
                         spec.text.c_str(), pron->valuestring, nt);
                continue;
            }
            spec.tokens.assign(parsed_toks, parsed_toks + nt);
            if (out.wake_cfg.decoder.enable_fuzzy) {
                uint16_t alt_buf[XZ_WAKE_MAX_KW_TOKENS * XZ_WAKE_MAX_ALT_TOKENS] = {};
                uint8_t alt_cnt[XZ_WAKE_MAX_KW_TOKENS] = {};
                if (xz_wake_expand_fuzzy_alts(parsed_toks, nt, alt_buf, alt_cnt,
                                              XZ_WAKE_MAX_ALT_TOKENS) > 0) {
                    spec.alt_tokens.resize(nt);
                    for (int j = 0; j < nt; ++j) {
                        for (int a = 0; a < alt_cnt[j]; ++a) {
                            spec.alt_tokens[j].push_back(alt_buf[j * XZ_WAKE_MAX_ALT_TOKENS + a]);
                        }
                    }
                }
            }
        }
        if (!tokens_valid || spec.tokens.empty()) {
            continue;
        }
        if (const cJSON* alts = cJSON_GetObjectItemCaseSensitive(kw, "alt_tokens");
            cJSON_IsArray(alts)) {
            const int na = cJSON_GetArraySize(alts);
            spec.alt_tokens.clear();
            spec.alt_tokens.resize(spec.tokens.size());
            for (int j = 0; j < na && j < static_cast<int>(spec.tokens.size()); ++j) {
                const cJSON* row = cJSON_GetArrayItem(alts, j);
                if (cJSON_IsArray(row)) {
                    const int nr = cJSON_GetArraySize(row);
                    for (int r = 0; r < nr; ++r) {
                        const cJSON* aid = cJSON_GetArrayItem(row, r);
                        if (cJSON_IsNumber(aid) && aid->valueint > 0 &&
                            aid->valueint < static_cast<int>(XZ_WAKE_MAX_VOCAB_SIZE)) {
                            spec.alt_tokens[j].push_back(static_cast<uint16_t>(aid->valueint));
                        }
                    }
                }
            }
        }
        parsed.push_back(std::move(spec));
    }
    if (!parsed.empty() || !replace_keywords_if_present) {
        out.keywords = std::move(parsed);
    }
}

void ApplyNvsWakeOverrides(XiaozhiWake::AssetsConfig& out) {
    Settings settings("xiaozhi_wake", false);
    const std::string raw = settings.GetString("config");
    if (raw.empty()) {
        return;
    }
    cJSON* root = cJSON_ParseWithLength(raw.data(), raw.size());
    if (!cJSON_IsObject(root)) {
        ESP_LOGW(TAG, "Ignoring invalid JSON in NVS xiaozhi_wake/config");
        cJSON_Delete(root);
        return;
    }
    const cJSON* version = cJSON_GetObjectItemCaseSensitive(root, "v");
    if (version != nullptr && (!cJSON_IsNumber(version) || version->valueint != 1)) {
        ESP_LOGW(TAG, "Ignoring unsupported NVS xiaozhi_wake/config version");
        cJSON_Delete(root);
        return;
    }
    ApplyWakeJsonConfig(root, out, true);
    cJSON_Delete(root);
    ESP_LOGI(TAG, "Applied NVS xiaozhi_wake/config overrides (%zu keywords)", out.keywords.size());
}

}  // namespace

bool XiaozhiWake::ParseAssetsConfig(AssetsConfig& out) {
    out = AssetsConfig{};
    xz_wake_default_config(&out.wake_cfg);

    auto& assets = Assets::GetInstance();
    const void* bundle_ptr = nullptr;
    size_t bundle_size = 0;

    // 1. BundleFS path: load `wake` Bundle (model.xzwk + meta.defaults).
    if (assets.GetBundleData("wake", bundle_ptr, bundle_size)) {
        bundle_t bundle{};
        if (!bundle_open(bundle_ptr, bundle_size, &bundle)) {
            ESP_LOGE(TAG, "Invalid wake bundle");
            return false;
        }
        const cJSON* meta = bundle_meta(&bundle);
        const cJSON* engine =
            meta != nullptr ? cJSON_GetObjectItemCaseSensitive(meta, "engine") : nullptr;
        if (!cJSON_IsString(engine) || strcmp(engine->valuestring, "xiaozhi_wake") != 0) {
            bundle_close(&bundle);
            return false;
        }
        bundle_entry_t model_entry{};
        if (!bundle_find_entry(&bundle, "model.xzwk", &model_entry) || model_entry.size == 0U) {
            ESP_LOGE(TAG, "Entry 'model.xzwk' not found in wake bundle");
            bundle_close(&bundle);
            return false;
        }
        out.model_blob = model_entry.data;
        out.model_size = model_entry.size;
        ApplyWakeJsonConfig(cJSON_GetObjectItemCaseSensitive(meta, "defaults"), out, false);
        bundle_close(&bundle);
    } else {
        // 2. Legacy assets.bin path: read index.json.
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
        ApplyWakeJsonConfig(xz, out, false);
        cJSON_Delete(root);
    }

    // 3. Apply user NVS overrides (highest priority on both BundleFS and legacy assets.bin).
    ApplyNvsWakeOverrides(out);
    return !out.keywords.empty();
}

bool XiaozhiWake::InitializeWithConfig(AudioCodec* codec, const AssetsConfig& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    codec_ = codec;
    initialized_ = false;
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
        eff_cfg.decoder.zh3_min_token_floor = -5.0f;
        if (!config.has_cross_head_alpha) {
            eff_cfg.decoder.cross_head_alpha = 0.35f;
        }
    }

    if (xz_wake_init(&wake_, active_blob, config.model_size, arena_buf_, arena_sz, &eff_cfg) != 0) {
        ESP_LOGE(TAG, "xz_wake_init failed");
        FreeBuffersLocked();
        return false;
    }

    const xz_wake_model_header_t* hdr = xz_wake_model_header(&wake_);
    const int is_tiny = (hdr != nullptr && hdr->ch < 96) ? 1 : 0;
    size_t kw_bytes = 0;
    slots_.reserve(config.keywords.size());
    for (const auto& kw : config.keywords) {
        const int nt = static_cast<int>(kw.tokens.size());
        const float thr = (kw.threshold > -90.0f)
                              ? kw.threshold
                              : xz_wake_recommend_threshold(kw.tokens.data(), nt, is_tiny);
        bool ok = false;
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
            ok = AppendKeywordSlotLocked(kw.text, kw.tokens.data(), nt, alt_buf, alt_cnt,
                                         XZ_WAKE_MAX_ALT_TOKENS, thr, kw.sensitivity_offset,
                                         false, true, &kw_bytes);
        } else {
            ok = AppendKeywordSlotLocked(kw.text, kw.tokens.data(), nt, nullptr, nullptr, 0, thr,
                                         kw.sensitivity_offset, false, true, &kw_bytes);
        }
        if (!ok) {
            ESP_LOGW(TAG, "Skipped invalid keyword '%s' (n_tokens=%d)", kw.text.c_str(), nt);
            continue;
        }
    }

    if (slots_.empty()) {
        ESP_LOGE(TAG, "No valid keywords could be registered for XiaozhiWake");
        FreeBuffersLocked();
        return false;
    }
    SyncKeywordsToDecoderLocked();

#if CONFIG_SEND_WAKE_WORD_DATA
    if (!wake_word_audio_cache_.Initialize(16000 * 2)) {
        ESP_LOGW(TAG, "Wake-word audio upload disabled: PSRAM cache allocation failed");
    }
#endif

    initialized_ = true;
    ESP_LOGI(TAG,
             "XiaozhiWake ready (v%d.%d.%d): %.1f KB model (ch=%u, blocks=%u), %.2f KB arena, "
             "%u keywords (%u B, sens=%.2f, cross_alpha=%.2f, min_peak=%ld)",
             XZ_WAKE_VERSION_MAJOR, XZ_WAKE_VERSION_MINOR, XZ_WAKE_VERSION_PATCH,
             config.model_size / 1024.0f, (unsigned)hdr->ch, (unsigned)hdr->num_blocks,
             arena_sz / 1024.0f, static_cast<unsigned>(slots_.size()),
             static_cast<unsigned>(kw_bytes), wake_.decoder.cfg.sensitivity_offset,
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
    std::lock_guard<std::mutex> lock(mutex_);
    wake_word_detected_callback_ = std::move(callback);
}

void XiaozhiWake::OnVoiceCommandDetected(std::function<void(const std::string& name)> callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    voice_command_detected_callback_ = std::move(callback);
}

void XiaozhiWake::SetVoiceCommands(const std::vector<VoiceCommandSpec>& commands) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return;
    }

    // Unbind before erasing/reallocating local command slots.
    xz_wake_set_keywords(&wake_, nullptr, 0);
    std::erase_if(slots_, [](const KeywordSlot& slot) { return slot.is_local_command; });

    const xz_wake_model_header_t* hdr = xz_wake_model_header(&wake_);
    const int is_tiny = (hdr != nullptr && hdr->ch < 96) ? 1 : 0;
    size_t added = 0;
    size_t cmd_bytes = 0;

    for (const auto& cmd : commands) {
        if (cmd.name.empty()) {
            continue;
        }
        uint16_t parsed_toks[XZ_WAKE_MAX_KW_TOKENS] = {};
        const uint16_t* toks = nullptr;
        int nt = 0;

        if (!cmd.tokens.empty()) {
            if (cmd.tokens.size() > XZ_WAKE_MAX_KW_TOKENS) {
                ESP_LOGW(TAG, "Skipped voice command '%s': too many tokens (%u)", cmd.name.c_str(),
                         static_cast<unsigned>(cmd.tokens.size()));
                continue;
            }
            toks = cmd.tokens.data();
            nt = static_cast<int>(cmd.tokens.size());
        } else {
            nt = xz_wake_parse_pronunciation(cmd.pronunciation.c_str(), parsed_toks,
                                             XZ_WAKE_MAX_KW_TOKENS);
            if (nt <= 0) {
                ESP_LOGW(TAG, "Skipped voice command '%s': invalid pronunciation '%s' (rc=%d)",
                         cmd.name.c_str(), cmd.pronunciation.c_str(), nt);
                continue;
            }
            toks = parsed_toks;
        }

        uint16_t alt_buf[XZ_WAKE_MAX_KW_TOKENS * XZ_WAKE_MAX_ALT_TOKENS] = {};
        uint8_t alt_cnt[XZ_WAKE_MAX_KW_TOKENS] = {};
        const uint16_t* alt_ptr = nullptr;
        const uint8_t* alt_cnt_ptr = nullptr;
        int max_alts = 0;
        if (wake_.decoder.cfg.enable_fuzzy) {
            if (xz_wake_expand_fuzzy_alts(toks, nt, alt_buf, alt_cnt, XZ_WAKE_MAX_ALT_TOKENS) > 0) {
                alt_ptr = alt_buf;
                alt_cnt_ptr = alt_cnt;
                max_alts = XZ_WAKE_MAX_ALT_TOKENS;
            }
        }

        const float thr = (cmd.threshold > -90.0f) ? cmd.threshold
                                                   : xz_wake_recommend_threshold(toks, nt, is_tiny);
        if (!AppendKeywordSlotLocked(cmd.name, toks, nt, alt_ptr, alt_cnt_ptr, max_alts, thr,
                                     cmd.sensitivity_offset, true, cmd.enabled, &cmd_bytes)) {
            ESP_LOGW(TAG, "Skipped voice command '%s' (n_tokens=%d)", cmd.name.c_str(), nt);
            continue;
        }
        ++added;
    }

    SyncKeywordsToDecoderLocked();
    if (added > 0) {
        ESP_LOGI(TAG, "Registered %u local voice command(s) (%u B, active=%d)",
                 static_cast<unsigned>(added), static_cast<unsigned>(cmd_bytes),
                 local_commands_active_ ? 1 : 0);
    }
}

bool XiaozhiWake::SetVoiceCommandEnabled(const std::string& name, bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& slot : slots_) {
        if (slot.is_local_command && slot.kw != nullptr && slot.kw->label != nullptr &&
            name == slot.kw->label) {
            slot.user_enabled = enabled;
            const uint8_t eff = (slot.user_enabled && local_commands_active_) ? 1 : 0;
            if (slot.kw->enabled != eff) {
                slot.kw->enabled = eff;
                xz_wake_keyword_reset(slot.kw, wake_.decoder.cfg.decode_mode);
            }
            return true;
        }
    }
    return false;
}

void XiaozhiWake::SetLocalCommandsActive(bool active) {
    std::lock_guard<std::mutex> lock(mutex_);
    local_commands_active_ = active;
    if (!initialized_) {
        return;
    }
    for (auto& slot : slots_) {
        if (!slot.is_local_command || slot.kw == nullptr) {
            continue;
        }
        const uint8_t eff = (slot.user_enabled && local_commands_active_) ? 1 : 0;
        if (slot.kw->enabled != eff) {
            slot.kw->enabled = eff;
            xz_wake_keyword_reset(slot.kw, wake_.decoder.cfg.decode_mode);
        }
    }
}

std::vector<std::string> XiaozhiWake::GetWakeWords() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> words;
    const uint8_t forced_mask = wake_.decoder.cfg.active_head_mask;
    for (const auto& slot : slots_) {
        if (slot.is_local_command || slot.kw == nullptr || slot.kw->label == nullptr ||
            slot.kw->label[0] == '\0') {
            continue;
        }
        if (forced_mask != 0 && (slot.kw->head_mask & ~forced_mask) != 0) {
            continue;
        }
        words.emplace_back(slot.kw->label);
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

    std::function<void(const std::string&)> wake_cb;
    std::function<void(const std::string&)> cmd_cb;
    std::string detected_text;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_)
            return;

        int channels = (!mono && codec_ != nullptr && codec_->input_channels() > 1)
                           ? codec_->input_channels()
                           : 1;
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
        int hit = (channels == 1)
                      ? xz_wake_feed(&wake_, data, samples, &res)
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
        if (hit > 0 && res.keyword_id >= 0 && res.keyword_id < static_cast<int>(slots_.size())) {
            const auto& slot = slots_[res.keyword_id];
            detected_text = (slot.kw && slot.kw->label) ? slot.kw->label : "";
            if (slot.is_local_command) {
                ESP_LOGI(
                    TAG,
                    "Voice command detected: %s (llr=%.3f, peak=%ld, dur=%d, nb=%d, worst=%.2f)",
                    detected_text.c_str(), res.score, static_cast<long>(res.pcm_peak),
                    res.dur_frames, res.active_nb, res.worst_token_lp);
                cmd_cb = voice_command_detected_callback_;
            } else {
                last_detected_wake_word_ = detected_text;
                ESP_LOGI(TAG, "Detected: %s (llr=%.3f, peak=%ld, dur=%d, nb=%d, worst=%.2f)",
                         last_detected_wake_word_.c_str(), res.score,
                         static_cast<long>(res.pcm_peak), res.dur_frames, res.active_nb,
                         res.worst_token_lp);
                running_ = false;
                wake_cb = wake_word_detected_callback_;
            }
        }
    }

    if (wake_cb) {
        wake_cb(detected_text);
    } else if (cmd_cb) {
        cmd_cb(detected_text);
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
            {
                // Destroy stack-local RAII buffers before signaling completion and vTaskDelete.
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

                    const size_t cached_samples = self->wake_word_audio_cache_.Size();
                    for (size_t offset = 0;
                         offset + static_cast<size_t>(frame_size) <= cached_samples;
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
                } else {
                    ESP_LOGE(TAG, "Failed to create wake-word Opus encoder: %d", ret);
                    self->wake_word_audio_cache_.Clear();
                }
            }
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
