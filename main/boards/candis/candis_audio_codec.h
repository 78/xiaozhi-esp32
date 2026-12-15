#ifndef CANDIS_AUDIO_CODEC_H
#define CANDIS_AUDIO_CODEC_H

#include "audio_codec.h"
#include "candis_codec_pcm.h"
#include "candis_echo_reference.h"
#include "candis_microphones.h"
#include "candis_voice_defaults.h"
#include "candis_voice_input.h"

#include <bsp/candis_audio.h>
#include <atomic>
#include <mutex>

// The board owns one duplex BSP session. It supplies 16 kHz interleaved M/R to
// the native AFE using the ES8389's synchronous digital playback return.
class CandisAudioCodec : public AudioCodec {
public:
    CandisAudioCodec();
    ~CandisAudioCodec() override;

    void Start() override;
    void SetOutputVolume(int volume) override;
    void SetInputGain(float gain) override;
    void EnableInput(bool enable) override;
    void EnableOutput(bool enable) override;

private:
    int Read(int16_t* dest, int samples) override;
    bool ReadBlock(uint32_t generation);
    int Write(const int16_t* data, int samples) override;

    esp_err_t OpenSessionLocked();
    bool ApplyVolumeLocked();
    bool SetAmplifierLocked(bool enable);
    void ReportCaptureFailure(esp_err_t err, size_t received, size_t frames,
                              const char* operation = "read");
    static constexpr int kReadBlockFrames = CandisVoiceInput::kNativeSamples;
    // Bounded level probe, one line per second, so an idle board can still be diagnosed.
    static constexpr unsigned kProbeLines = 60;
    // Largest Read() request, in frames. The application asks for 160 or 960.
    static constexpr int kMaxReadFrames = 1024;

    struct MicLevels {
        unsigned frames = 0;
        unsigned different = 0;
        int64_t sum[CANDIS_AUDIO_CHANNELS] = {};
        int64_t squares[CANDIS_AUDIO_CHANNELS] = {};
        int low[CANDIS_AUDIO_CHANNELS] = {32767, 32767};
        int high[CANDIS_AUDIO_CHANNELS] = {-32768, -32768};
        void Observe(const int16_t* pcm, size_t count, int lag);
    };
    // Changes once per RX enable/disable transition. Odd generations are active.
    std::atomic<uint32_t> input_generation_{0};
    // Only Read accesses the test window and its continuity markers.
    MicLevels mic_levels_;
    uint32_t test_generation_ = 0;
    int64_t last_test_read_us_ = 0;
    size_t skip_test_frames_ = 0;
    // Rate limited so a broken capture path cannot flood the console.
    unsigned read_failures_ = 0;
    int64_t last_failure_log_us_ = 0;
    std::mutex control_mutex_;
    bool session_open_ = false;
    bool amplifier_on_ = false;
    int applied_volume_ = -1;
    int64_t next_open_us_ = 0;
    uint32_t fusion_generation_ = 0;
    unsigned probe_lines_ = 0;
    size_t probe_frames_ = 0;
    bool was_playing_ = false;
    CandisCodecPcm pcm_io_;
    CandisMicrophones microphones_;
    CandisEchoReference echo_reference_;
    // Playback reference resampled to the voice rate, without suppression.
    CandisVoiceInput reference_input_{false};
    int16_t reference_block_[kReadBlockFrames]{};
    int16_t mic_scratch_[kMaxReadFrames]{};
    int16_t reference_scratch_[kMaxReadFrames]{};
    CandisMicrophones::StereoBlock rx_block_{};
    int16_t fused_block_[kReadBlockFrames];
    CandisVoiceInput voice_input_;
};

#endif  // CANDIS_AUDIO_CODEC_H
