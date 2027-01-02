#ifndef _NO_AUDIO_CODEC_H
#define _NO_AUDIO_CODEC_H

#include "audio_codec.h"

#include <driver/gpio.h>
#include <driver/i2s_pdm.h>
#include <atomic>
#include <mutex>

class NoAudioCodec : public AudioCodec {
public:
    static constexpr float kDefaultInputGainDb = 18.0f;
    static constexpr int32_t kDefaultInputGainScale = 2048;  // Q8 relative to >> 16 (>> 13)

    NoAudioCodec();
    virtual void SetInputGain(float gain) override;
    virtual ~NoAudioCodec();

protected:
    std::mutex data_if_mutex_;
    // Fixed-point Q8 gain multiplier relative to >> 16 (value = (sample32 * scale) >> 24).
    // Default 2048 is bit-exact with >> 13 (~18 dB over 24-bit full scale).
    std::atomic<int32_t> input_gain_scale_{kDefaultInputGainScale};
    // ISR counter: TX DMA buffers that physically left the codec. Written from
    // the on_sent ISR only, read from task code.
    std::atomic<uint32_t> tx_buffers_sent_{0};
    // Buffers that must leave before drained: written by Write() (output task)
    // and EnableOutput(false) (power timer), read by IsOutputDrained().
    std::atomic<uint32_t> tx_target_buffers_{0};
    uint32_t tx_dma_desc_num_ = 0;    // 0 = tracking not initialized (drained)

    void InitTxDmaTracking(const i2s_chan_config_t& cfg);
    // IRAM_ATTR on the definition: part of the on_sent ISR call path.
    void OnTxBufferSent();
    void RecordTxWrite();
    bool IsOutputDrained() const override;
    virtual int Write(const int16_t* data, int samples) override;
    virtual int Read(int16_t* dest, int samples) override;
    virtual void EnableInput(bool enable) override;
    virtual void EnableOutput(bool enable) override;

private:
    // IRAM_ATTR on the definition: runs in ISR context when a TX DMA buffer has
    // physically left the codec. Keeps the whole ISR call path in IRAM.
    static bool TxSentCallback(i2s_chan_handle_t, i2s_event_data_t*, void* user);
};

class NoAudioCodecDuplex : public NoAudioCodec {
public:
    NoAudioCodecDuplex(int input_sample_rate, int output_sample_rate, gpio_num_t bclk, gpio_num_t ws, gpio_num_t dout, gpio_num_t din, float input_gain = kDefaultInputGainDb);
};

class NoAudioCodecSimplex : public NoAudioCodec {
public:
    NoAudioCodecSimplex(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk, gpio_num_t spk_ws, gpio_num_t spk_dout, gpio_num_t mic_sck, gpio_num_t mic_ws, gpio_num_t mic_din, float input_gain = kDefaultInputGainDb);
    NoAudioCodecSimplex(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk, gpio_num_t spk_ws, gpio_num_t spk_dout, i2s_std_slot_mask_t spk_slot_mask, gpio_num_t mic_sck, gpio_num_t mic_ws, gpio_num_t mic_din, i2s_std_slot_mask_t mic_slot_mask, float input_gain = kDefaultInputGainDb);
};

class NoAudioCodecSimplexPdm : public NoAudioCodec {
public:
    NoAudioCodecSimplexPdm(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk, gpio_num_t spk_ws, gpio_num_t spk_dout, gpio_num_t mic_sck,  gpio_num_t mic_din);
    NoAudioCodecSimplexPdm(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk, gpio_num_t spk_ws, gpio_num_t spk_dout, i2s_std_slot_mask_t spk_slot_mask, gpio_num_t mic_sck,  gpio_num_t mic_din);
    void SetInputGain(float gain) override;
    int Read(int16_t* dest, int samples) override;
};

#endif // _NO_AUDIO_CODEC_H
