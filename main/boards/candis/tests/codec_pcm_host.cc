#include <driver/i2s_std.h>
#include <es8389_codec.h>
#include <algorithm>
#include <array>
#include <cassert>
#include "candis_codec_pcm.h"

extern "C" int __wrap_i2s_new_channel(const i2s_chan_config_t*, i2s_chan_handle_t*,
                                      i2s_chan_handle_t*);
extern "C" const audio_codec_if_t* __wrap_es8389_codec_new(es8389_codec_cfg_t*);
namespace {
int tx, rx, descriptors, closed;
bool no_reference = false, lost_route = false, fail_reconfig = false, fail_close = false;
int readback(const audio_codec_if_t*, int reg, int* value) {
    *value = reg == 0x23 ? 0x80 : lost_route ? 0x12 : 0x1a;
    return 0;
}
const audio_codec_if_t codec{readback};
size_t accepted = 4;
std::array<int16_t, 8> wire;
}  // namespace
extern "C" int __real_i2s_new_channel(const i2s_chan_config_t* cfg, i2s_chan_handle_t* t,
                                      i2s_chan_handle_t* r) {
    descriptors = cfg->dma_desc_num;
    *t = &tx;
    *r = &rx;
    return ESP_OK;
}
extern "C" const audio_codec_if_t* __real_es8389_codec_new(es8389_codec_cfg_t* cfg) {
    no_reference = cfg->no_dac_ref;
    return &codec;
}
int candis_audio_open(bool power) {
    assert(power);
    i2s_chan_handle_t t, r;
    i2s_chan_config_t c{10};
    es8389_codec_cfg_t e{true};
    __wrap_i2s_new_channel(&c, &t, &r);
    __wrap_es8389_codec_new(&e);
    assert(e.no_dac_ref && c.dma_desc_num == 10);
    return ESP_OK;
}
int candis_audio_close() {
    ++closed;
    return fail_close ? ESP_ERR_INVALID_STATE : ESP_OK;
}
int i2s_channel_enable(i2s_chan_handle_t) { return ESP_OK; }
int i2s_channel_disable(i2s_chan_handle_t) { return ESP_OK; }
int i2s_channel_reconfig_std_clock(i2s_chan_handle_t, const i2s_std_clk_config_t* clock) {
    assert(clock->rate == 48000);
    return ESP_OK;
}
int i2s_channel_reconfig_std_slot(i2s_chan_handle_t ch, const i2s_std_slot_config_t* slots) {
    assert(slots->bits == 32);
    return fail_reconfig && ch == &rx ? ESP_ERR_INVALID_STATE : ESP_OK;
}
int candis_audio_read(int16_t* dest, size_t pairs, size_t* read, uint32_t) {
    assert(pairs == 4);
    *read = accepted;
    std::copy_n(wire.data(), std::min(pairs, accepted) * 2, dest);
    return ESP_OK;
}
int candis_audio_write(const int16_t* data, size_t pairs, size_t* sent, uint32_t) {
    assert(pairs == 4);
    *sent = accepted;
    std::copy_n(data, pairs * 2, wire.data());
    return ESP_OK;
}
int main() {
    // Calls outside the Candis-owned factory scope retain their caller's geometry.
    i2s_chan_config_t c{9};
    es8389_codec_cfg_t e{true};
    i2s_chan_handle_t t, r;
    __wrap_i2s_new_channel(&c, &t, &r);
    __wrap_es8389_codec_new(&e);
    assert(descriptors == 9 && no_reference);
    CandisCodecPcm pcm;
    lost_route = true;
    assert(pcm.Open() == ESP_ERR_INVALID_RESPONSE && closed == 1);
    lost_route = false;
    fail_reconfig = true;
    fail_close = true;
    assert(pcm.Open() == ESP_ERR_INVALID_STATE && closed == 2);
    assert(pcm.Open() == ESP_ERR_INVALID_STATE && closed == 3);
    fail_close = fail_reconfig = false;
    assert(pcm.Open() == ESP_OK && closed == 4 && !no_reference && descriptors == 6);
    // Memory order per little-endian 32-bit slot is DAC low half, ADC high half.
    wire = {21, -32768, -341, 123, 61, 32767, 845, -124};
    int16_t m[4]{}, ref[2]{};
    size_t got = 0;
    assert(pcm.Read(m, ref, 2, &got, 7) == ESP_OK && got == 2);
    assert(m[0] == -32768 && m[1] == 123 && m[2] == 32767 && m[3] == -124 && ref[0] == -341 &&
           ref[1] == 845);
    accepted = 2;
    assert(pcm.Read(m, ref, 2, &got, 7) == ESP_OK && got == 1);
    accepted = 3;
    assert(pcm.Read(m, ref, 2, &got, 7) == ESP_ERR_INVALID_SIZE && !got);
    int16_t out[2] = {-32768, 32767};
    accepted = 4;
    assert(pcm.Write(out, 2, 75, &got, 7) == ESP_OK && got == 2);
    assert((wire == std::array<int16_t, 8>{0, -24576, 0, -24576, 0, 24575, 0, 24575}));
    accepted = 2;
    assert(pcm.Write(nullptr, 2, 100, &got, 7) == ESP_OK && got == 1);
    assert(std::all_of(wire.begin(), wire.end(), [](int n) { return n == 0; }));
    assert(pcm.Write(out, 2, 101, &got, 7) == ESP_ERR_INVALID_ARG && !got);
    assert(pcm.Close() == ESP_OK && closed == 5);
}
