#include "candis_voice_defaults.h"

#include <esp_afe_sr_models.h>
#include <cassert>

namespace {
int slot = 0;
int enable_result = 1;
esp_afe_sr_data_t data;
const esp_afe_sr_iface_t backend = {
    [](afe_config_t*) { return &data; },
    [](esp_afe_sr_data_t*) { return enable_result; },
    [](esp_afe_sr_data_t*, int index, float threshold) {
        assert(threshold == CandisVoiceDefaults::kWakeThresholdPercent / 100.0f);
        slot = index;
        return 1;
    },
};
}  // namespace
extern "C" const esp_afe_sr_iface_t* __real_esp_afe_handle_from_config(const afe_config_t*) {
    return &backend;
}
extern "C" const esp_afe_sr_iface_t* __wrap_esp_afe_handle_from_config(const afe_config_t*);

int main() {
    afe_config_t cfg{AFE_TYPE_FD, AFE_MODE_LOW_COST, 2, true, "wn9_hiesp", nullptr};
    const auto* english = __wrap_esp_afe_handle_from_config(&cfg);
    assert(english->create_from_config(&cfg) == &data &&
           cfg.aec_nlp_level == CandisVoiceDefaults::kNlpLevel);
    cfg.wakenet_model_name = "wn9_nihaoxiaozhi_tts";
    const auto* chinese = __wrap_esp_afe_handle_from_config(&cfg);
    cfg.wakenet_model_name_2 = "wn9_hiesp";
    const auto* bilingual = __wrap_esp_afe_handle_from_config(&cfg);
    assert(chinese->enable_wakenet(&data) == 1 && slot == 0);
    assert(english->enable_wakenet(&data) == 1 && slot == 1);
    assert(bilingual->enable_wakenet(&data) == 1 && slot == 2);
    slot = 0;
    enable_result = -1;
    assert(english->enable_wakenet(&data) == -1 && slot == 0);
    cfg.wakenet_init = false;
    assert(__wrap_esp_afe_handle_from_config(&cfg)->enable_wakenet == backend.enable_wakenet);
    cfg.afe_type = 0;
    assert(__wrap_esp_afe_handle_from_config(&cfg) == &backend);
}
