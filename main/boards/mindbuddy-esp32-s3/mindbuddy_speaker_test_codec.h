#ifndef MINDBUDDY_SPEAKER_TEST_CODEC_H
#define MINDBUDDY_SPEAKER_TEST_CODEC_H

#include "codecs/no_audio_codec.h"

#include <atomic>
#include <cstdint>
#include <vector>

// Diagnostic-only codec for the MAX98357A speaker test image
// (MINDBUDDY_SPEAKER_TEST in config.h). I2S setup is NoAudioCodecSimplex,
// unchanged. Write() is NoAudioCodec::Write() plus counters, and logs an I2S
// error instead of aborting. Once after Start(), a background task plays a
// 500 ms 1 kHz tone through OutputData() (the same call TTS playback uses),
// then logs write counters every 2 s while audio is being written.
//
// Both-slots test: the TX slot is reconfigured from mono/left-only to stereo
// (same 24 kHz, 32-bit Philips timing) and Write() puts every sample in both
// the left and right slot, so the amplifier gets audio whichever channel its
// SD_MODE selects. The microphone RX channel is not touched.
class MindBuddySpeakerTestCodec : public NoAudioCodecSimplex {
public:
    MindBuddySpeakerTestCodec(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk,
                              gpio_num_t spk_ws, gpio_num_t spk_dout, gpio_num_t mic_sck,
                              gpio_num_t mic_ws, gpio_num_t mic_din);

    void Start() override;

protected:
    int Write(const int16_t* data, int samples) override;

private:
    static constexpr int kToneHz = 1000;
    static constexpr int kToneMs = 500;
    static constexpr int kChunkMs = 20;
    static constexpr int16_t kToneAmplitude = 8192;  // -12 dBFS before volume
    static constexpr int kToneVolume = 60;           // used only during the tone
    // Playback volume forced at Start() (overrides the NVS value, not saved).
    static constexpr int kPlaybackVolume = 20;
    static constexpr uint32_t kStartDelayMs = 1500;
    static constexpr uint32_t kReportIntervalMs = 2000;

    std::atomic<uint32_t> write_calls_{0};
    std::atomic<uint32_t> samples_requested_{0};
    std::atomic<uint32_t> bytes_written_{0};
    std::atomic<uint32_t> short_writes_{0};
    std::atomic<uint32_t> write_errors_{0};
    std::atomic<int32_t> last_error_{0};
    std::atomic<uint32_t> input_peak_{0};
    std::atomic<int32_t> last_left_{0};  // last frame actually written
    std::atomic<int32_t> last_right_{0};
    std::atomic<uint32_t> duplicate_mismatches_{0};

    static constexpr int kSlots = 2;      // left + right, same sample
    std::vector<int32_t> stereo_buffer_;  // grow-only; guarded by data_if_mutex_

    static void DiagnosticTask(void* arg);
    void PlayTone();
    void ReportWrites(const char* label);
};

#endif  // MINDBUDDY_SPEAKER_TEST_CODEC_H
