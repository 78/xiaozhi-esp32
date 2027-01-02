#include "candis_voice_input.h"

#include <algorithm>
#include <cassert>
#include <deque>

namespace {
struct RateState {
    std::deque<int16_t> pending;
};
int live_converters;
unsigned max_per_call = 320;
bool fail_conversion;
bool fail_size_query;
#if CONFIG_CANDIS_MIC_WEBRTC_NS
int live_suppressors;
bool fail_ns_open;
#endif
}  // namespace

extern "C" esp_ae_err_t esp_ae_rate_cvt_open(esp_ae_rate_cvt_cfg_t* cfg,
                                             esp_ae_rate_cvt_handle_t* handle) {
    assert(cfg->src_rate == 48000 && cfg->dest_rate == 16000);
    assert(cfg->channel == 1 && cfg->bits_per_sample == 16 && cfg->complexity == 2);
    assert(cfg->perf_type == ESP_AE_RATE_CVT_PERF_TYPE_SPEED);
    *handle = new RateState();
    ++live_converters;
    return ESP_AE_ERR_OK;
}

extern "C" esp_ae_err_t esp_ae_rate_cvt_get_max_out_sample_num(esp_ae_rate_cvt_handle_t,
                                                               uint32_t in, uint32_t* out) {
    assert(in == 480);
    *out = 320;
    return fail_size_query ? ESP_AE_ERR_FAIL : ESP_AE_ERR_OK;
}

extern "C" esp_ae_err_t esp_ae_rate_cvt_process(esp_ae_rate_cvt_handle_t handle, void* in,
                                                uint32_t count, void* out, uint32_t* size) {
    assert(count == 480 && *size >= 320);
    if (fail_conversion) {
        return ESP_AE_ERR_FAIL;
    }
    auto& pending = static_cast<RateState*>(handle)->pending;
    for (unsigned i = 0; i < count; i += 3) {
        pending.push_back(static_cast<int16_t*>(in)[i]);
    }
    *size = std::min<size_t>(pending.size(), max_per_call);
    for (unsigned i = 0; i < *size; ++i) {
        static_cast<int16_t*>(out)[i] = pending.front();
        pending.pop_front();
    }
    return ESP_AE_ERR_OK;
}

extern "C" esp_ae_err_t esp_ae_rate_cvt_reset(esp_ae_rate_cvt_handle_t handle) {
    static_cast<RateState*>(handle)->pending.clear();
    return ESP_AE_ERR_OK;
}

extern "C" void esp_ae_rate_cvt_close(esp_ae_rate_cvt_handle_t handle) {
    delete static_cast<RateState*>(handle);
    --live_converters;
}

#if CONFIG_CANDIS_MIC_WEBRTC_NS
extern "C" ns_handle_t ns_pro_create(int ms, int mode, int rate) {
    assert(ms == 10 && mode == 2 && rate == 16000 && live_suppressors == 0);
    if (fail_ns_open) {
        return nullptr;
    }
    ++live_suppressors;
    return &live_suppressors;
}

extern "C" void ns_process(ns_handle_t ns, int16_t* in, int16_t* out) {
    assert(ns == &live_suppressors && in != out);
    for (int i = 0; i < 160; ++i) {
        out[i] = in[i] + 1000;
    }
}

extern "C" void ns_destroy(ns_handle_t ns) {
    assert(ns == &live_suppressors && live_suppressors == 1);
    --live_suppressors;
}
#endif

static void exercise_stream() {
    CandisVoiceInput filter;
    int16_t native[480]{};
    int16_t out[640]{};
    int next_input = 0;
    int next_output = 0;
    const int gain_marker = CONFIG_CANDIS_MIC_WEBRTC_NS ? 1000 : 0;
    auto feed = [&](unsigned limit) {
        max_per_call = limit;
        for (int i = 0; i < 480; ++i) {
            native[i] = next_input + i / 3;
        }
        next_input += 160;
        assert(filter.Feed(native));
    };
    auto take = [&](size_t n) {
        assert(filter.Read(out, n) == n);
        for (size_t i = 0; i < n; ++i) {
            assert(out[i] == next_output++ + gain_marker);
        }
    };

    fail_size_query = true;
    assert(!filter.Reset() && live_converters == 0);
    fail_size_query = false;
    assert(filter.Reset());
    feed(0);
    feed(145);
    assert(filter.Read(out, 1) == 0);
    feed(320);
    take(159);
    assert(!filter.Feed(native));
    take(161);
    feed(175);
    take(1);
    take(319);
    assert(next_output == 640);

    feed(160);
    take(7);
    assert(filter.Reset() && filter.Read(out, 160) == 0);
    fail_conversion = true;
    assert(!filter.Feed(native));
    fail_conversion = false;
    next_output = next_input;
    feed(160);
    take(160);
#if CONFIG_CANDIS_MIC_WEBRTC_NS
    fail_ns_open = true;
    assert(filter.Reset());
    feed(160);
    assert(filter.Read(out, 160) == 160 && out[0] == next_input - 160);
    fail_ns_open = false;
    assert(filter.Reset());
    next_output = next_input;
    feed(160);
    take(160);
#endif
}

int main() {
    exercise_stream();
    assert(live_converters == 0);
#if CONFIG_CANDIS_MIC_WEBRTC_NS
    assert(live_suppressors == 0);
#endif
}
