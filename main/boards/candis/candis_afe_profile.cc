#include "candis_voice_defaults.h"

#include <esp_afe_sr_models.h>
#include <esp_log.h>
#include <cstring>

// Only the Candis build links this adapter. The engine retains ownership of
// the AFE instance and calls its controls from the usual processing task.
extern "C" const esp_afe_sr_iface_t* __real_esp_afe_handle_from_config(const afe_config_t*);

namespace {
bool IsCalibratedModel(const char* name) { return name && std::strcmp(name, "wn9_hiesp") == 0; }

template <int WakeNetIndex>
const esp_afe_sr_iface_t* FDProfile(const esp_afe_sr_iface_t* iface) {
    static const auto* const original = iface;
    static const esp_afe_sr_iface_t profile = [] {
        auto tuned = *original;
        tuned.create_from_config = [](afe_config_t* config) {
            config->aec_nlp_level = static_cast<aec_nlp_level_t>(CandisVoiceDefaults::kNlpLevel);
            return original->create_from_config(config);
        };
        if constexpr (WakeNetIndex != 0) {
            tuned.enable_wakenet = [](esp_afe_sr_data_t* instance) {
                const int result = original->enable_wakenet(instance);
                if (result >= 0 && original->set_wakenet_threshold(
                                       instance, WakeNetIndex,
                                       CandisVoiceDefaults::kWakeThresholdPercent / 100.0f) < 0) {
                    ESP_LOGW("CandisAudioCodec", "WakeNet rejected the Hi ESP threshold");
                }
                return result;
            };
        }
        return tuned;
    }();
    return iface == original ? &profile : iface;
}
}  // namespace

extern "C" const esp_afe_sr_iface_t* __wrap_esp_afe_handle_from_config(const afe_config_t* config) {
    const auto* iface = __real_esp_afe_handle_from_config(config);
    if (!iface || !config || config->afe_type != AFE_TYPE_FD ||
        config->afe_mode != AFE_MODE_LOW_COST) {
        return iface;
    }
    if constexpr (CandisVoiceDefaults::kWakeThresholdPercent != 0) {
        if (config->wakenet_init && IsCalibratedModel(config->wakenet_model_name))
            return FDProfile<1>(iface);
        if (config->wakenet_init && IsCalibratedModel(config->wakenet_model_name_2))
            return FDProfile<2>(iface);
    }
    return FDProfile<0>(iface);
}
