#include "candis_codec_pcm.h"

#include <driver/i2s_std.h>
#include <esp_log.h>
#include <es8389_codec.h>
#include <initializer_list>

extern "C" esp_err_t __real_i2s_new_channel(const i2s_chan_config_t*, i2s_chan_handle_t*,
                                            i2s_chan_handle_t*);
extern "C" const audio_codec_if_t* __real_es8389_codec_new(es8389_codec_cfg_t*);

namespace {
constexpr char TAG[] = "CandisCodecPcm";
struct Opening {
    i2s_chan_handle_t tx = nullptr;
    i2s_chan_handle_t rx = nullptr;
    const audio_codec_if_t* codec = nullptr;
};
// Only intercept the synchronous factory calls made by this board's BSP open.
thread_local Opening* opening = nullptr;

esp_err_t Configure(const Opening& session) {
    if (!session.tx || !session.rx || !session.codec || !session.codec->get_reg) {
        return ESP_ERR_INVALID_STATE;
    }
    int serial_mode, routing;
    if (session.codec->get_reg(session.codec, 0x23, &serial_mode) != ESP_CODEC_DEV_OK ||
        session.codec->get_reg(session.codec, 0xf0, &routing) != ESP_CODEC_DEV_OK ||
        !(serial_mode & 0x80) || !(routing & 0x08)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    // The codec still consumes 16-bit PCM. Two 32-bit I2S slots provide the
    // other 32 bit clocks needed to shift out the appended DAC samples.
    const i2s_std_slot_config_t slots =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    const i2s_std_clk_config_t clock = I2S_STD_CLK_DEFAULT_CONFIG(CANDIS_AUDIO_RATE);
    esp_err_t err = i2s_channel_disable(session.rx);
    if (err == ESP_OK)
        err = i2s_channel_disable(session.tx);
    for (auto channel : {session.tx, session.rx}) {
        if (err == ESP_OK)
            err = i2s_channel_reconfig_std_slot(channel, &slots);
        if (err == ESP_OK)
            err = i2s_channel_reconfig_std_clock(channel, &clock);
    }
    if (err == ESP_OK)
        err = i2s_channel_enable(session.tx);
    if (err == ESP_OK)
        err = i2s_channel_enable(session.rx);
    return err;
}
}  // namespace

extern "C" esp_err_t __wrap_i2s_new_channel(const i2s_chan_config_t* cfg, i2s_chan_handle_t* tx,
                                            i2s_chan_handle_t* rx) {
    if (!opening || !cfg || !tx || !rx)
        return __real_i2s_new_channel(cfg, tx, rx);
    auto board_cfg = *cfg;
    // 6 x 240 frames gives 30 ms per direction with the wider physical frame.
    board_cfg.dma_desc_num = 6;
    auto err = __real_i2s_new_channel(&board_cfg, tx, rx);
    if (err == ESP_OK) {
        opening->tx = *tx;
        opening->rx = *rx;
    }
    return err;
}

extern "C" const audio_codec_if_t* __wrap_es8389_codec_new(es8389_codec_cfg_t* cfg) {
    if (!opening || !cfg)
        return __real_es8389_codec_new(cfg);
    auto board_cfg = *cfg;
    board_cfg.no_dac_ref = false;
    opening->codec = __real_es8389_codec_new(&board_cfg);
    return opening->codec;
}

esp_err_t CandisCodecPcm::Open() {
    if (owns_session_) {
        // Retry a previous failed teardown before taking another BSP reference.
        const esp_err_t cleanup = Close();
        if (cleanup != ESP_OK)
            return cleanup;
    }
    Opening session;
    opening = &session;
    esp_err_t err = candis_audio_open(true);
    opening = nullptr;
    if (err != ESP_OK)
        return err;
    owns_session_ = true;
    err = Configure(session);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Configure ES8389 ADC/DAC capture: %s", esp_err_to_name(err));
        ESP_ERROR_CHECK_WITHOUT_ABORT(Close());
        return err;
    }
    ESP_LOGI(TAG, "48 kHz / 64 BCLK: ADCL, DACL, ADCR, DACR; AEC reference DACR");
    return ESP_OK;
}

esp_err_t CandisCodecPcm::Close() {
    if (!owns_session_)
        return ESP_OK;
    const esp_err_t err = candis_audio_close();
    if (err == ESP_OK)
        owns_session_ = false;
    return err;
}

esp_err_t CandisCodecPcm::Read(int16_t* microphones, int16_t* reference, size_t frames,
                               size_t* received, uint32_t timeout_ms) {
    if (!received)
        return ESP_ERR_INVALID_ARG;
    *received = 0;
    if (!microphones || !reference || !frames || frames > kReadFrames)
        return ESP_ERR_INVALID_ARG;
    // The BSP's raw PCM API counts stereo int16 pairs (4 bytes). A physical
    // frame here occupies two such pairs. On little-endian S31 the low halves
    // appear first in memory, while the ADC high halves shift out first on the wire.
    size_t pairs = 0;
    auto err = candis_audio_read(rx_, frames * 2, &pairs, timeout_ms);
    if (pairs % 2 || pairs > 2 * frames)
        return ESP_ERR_INVALID_SIZE;
    *received = pairs / 2;
    for (size_t i = 0; i < *received; ++i) {
        microphones[2 * i] = rx_[4 * i + 1];
        microphones[2 * i + 1] = rx_[4 * i + 3];
        reference[i] = rx_[4 * i + 2];
    }
    return err;
}

esp_err_t CandisCodecPcm::Write(const int16_t* mono, size_t frames, unsigned percent, size_t* sent,
                                uint32_t timeout_ms) {
    if (!sent)
        return ESP_ERR_INVALID_ARG;
    *sent = 0;
    if (!frames || frames > CANDIS_AUDIO_PLAYBACK_BLOCK_FRAMES || percent > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < frames; ++i) {
        const int16_t sample = mono ? int(mono[i]) * int(percent) / 100 : 0;
        tx_[4 * i] = tx_[4 * i + 2] = 0;
        tx_[4 * i + 1] = tx_[4 * i + 3] = sample;
    }
    size_t pairs = 0;
    const auto err = candis_audio_write(tx_, frames * 2, &pairs, timeout_ms);
    if (pairs % 2 || pairs > 2 * frames)
        return ESP_ERR_INVALID_SIZE;
    *sent = pairs / 2;
    return err;
}
