#include "candis_audio_codec.h"

#include "application.h"
#include "config.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/task.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr char TAG[] = "CandisAudioCodec";
constexpr int kChannels = CANDIS_AUDIO_CHANNELS;
constexpr size_t kRxRingFrames = 6 * CANDIS_AUDIO_PLAYBACK_BLOCK_FRAMES;
constexpr int kBlockFrames = CANDIS_AUDIO_PLAYBACK_BLOCK_FRAMES;
constexpr float kMicGainDb = 30.5f;  // Verified by the BSP at open on both PGA registers.

static_assert(kChannels == 2 && AUDIO_INPUT_CHANNELS == 2 && AUDIO_OUTPUT_CHANNELS == kChannels);
static_assert(CandisVoiceInput::kNativeRate == CANDIS_AUDIO_RATE &&
              AUDIO_INPUT_SAMPLE_RATE == CandisVoiceInput::kVoiceRate &&
              AUDIO_OUTPUT_SAMPLE_RATE == CANDIS_AUDIO_RATE);
static_assert(CandisMicrophones::kFrames == CandisCodecPcm::kReadFrames);
static_assert(CandisEchoReference::kBlock == CandisVoiceInput::kNativeSamples &&
              CandisEchoReference::kRate == CANDIS_AUDIO_RATE);
}  // namespace

// Runs on the native input task, on the buffer it already owns.
void CandisAudioCodec::MicLevels::Observe(const int16_t* pcm, size_t count, int lag) {
    for (size_t i = 0; i < count; ++i, pcm += kChannels) {
        for (int ch = 0; ch < kChannels; ++ch) {
            const int64_t sample = pcm[ch];
            sum[ch] += sample;
            squares[ch] += sample * sample;
            if (sample < low[ch]) {
                low[ch] = static_cast<int>(sample);
            }
            if (sample > high[ch]) {
                high[ch] = static_cast<int>(sample);
            }
        }
        different += pcm[0] != pcm[1];
        if (++frames == CANDIS_AUDIO_RATE) {
            const auto rms = [this](int ch) {
                const double mean = static_cast<double>(sum[ch]) / frames;
                return std::sqrt(
                    std::max(0.0, static_cast<double>(squares[ch]) / frames - mean * mean));
            };
            const auto dc = [this](int ch) { return static_cast<double>(sum[ch]) / frames; };
            ESP_LOGI(TAG,
                     "mic frames=%u ac_rms_l=%.1f ac_rms_r=%.1f unequal=%u dc_l=%.1f dc_r=%.1f "
                     "l=[%d,%d] r=[%d,%d] lag=%d",
                     frames, rms(0), rms(1), different, dc(0), dc(1), low[0], high[0], low[1],
                     high[1], lag);
            *this = {};
        }
    }
}

CandisAudioCodec::CandisAudioCodec() {
    duplex_ = true;
    // Four 16-bit fields on the wire provide two microphones and both DACs.
    input_reference_ = true;
    input_channels_ = AUDIO_INPUT_CHANNELS;
    output_channels_ = kChannels;
    input_sample_rate_ = AUDIO_INPUT_SAMPLE_RATE;
    output_sample_rate_ = AUDIO_OUTPUT_SAMPLE_RATE;
    input_gain_ = kMicGainDb;
}

CandisAudioCodec::~CandisAudioCodec() { ESP_ERROR_CHECK_WITHOUT_ABORT(pcm_io_.Close()); }

esp_err_t CandisAudioCodec::OpenSessionLocked() {
    if (session_open_) {
        return ESP_OK;
    }
    if (esp_timer_get_time() < next_open_us_) {
        return ESP_ERR_TIMEOUT;
    }
    const esp_err_t err = pcm_io_.Open();
    if (err != ESP_OK) {
        // The BSP board lock can be busy during display startup. Retry on
        // demand without spinning the input task or opening a second session.
        next_open_us_ = esp_timer_get_time() + (err == ESP_ERR_INVALID_STATE ? 100000 : 1000000);
        ESP_LOGW(TAG, "Open audio session: %s", esp_err_to_name(err));
        return err;
    }
    session_open_ = true;
    return ESP_OK;
}

void CandisAudioCodec::Start() {
    std::lock_guard<std::mutex> lock(control_mutex_);
    AudioCodec::Start();
    output_volume_ = std::clamp(output_volume_, 0, 100);
    // Allow the display startup to release the board lock before the first prompt.
    for (int attempt = 0; attempt < 20; ++attempt) {
        const esp_err_t err = OpenSessionLocked();
        if (err == ESP_OK) {
            ApplyVolumeLocked();
            break;
        }
        if (err != ESP_ERR_INVALID_STATE) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100) + 1);
    }
}

bool CandisAudioCodec::SetAmplifierLocked(bool enable) {
    if (enable == amplifier_on_) {
        return true;
    }
    size_t sent = 0;
    // Power-down can run on the esp_timer task. Prime opportunistically there
    // and always lower PA_EN even if the DMA queue is full.
    const esp_err_t prime =
        pcm_io_.Write(nullptr, kBlockFrames, 100, &sent, enable ? AUDIO_BLOCK_TIMEOUT_MS : 0);
    if (enable && (prime != ESP_OK || sent != kBlockFrames)) {
        ESP_LOGW(TAG, "Prime speaker DMA: %s (%u frames)", esp_err_to_name(prime), unsigned(sent));
        return false;
    }
    const esp_err_t err = candis_audio_set_output(enable);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Set amplifier %d: %s", enable, esp_err_to_name(err));
        return false;
    }
    amplifier_on_ = enable;
    return true;
}

bool CandisAudioCodec::ApplyVolumeLocked() {
    if (applied_volume_ == output_volume_) {
        return true;
    }
    if (!output_volume_ && !SetAmplifierLocked(false)) {
        return false;
    }
    const esp_err_t err = candis_audio_set_volume(output_volume_);
    if (err != ESP_OK) {
        // A failed DAC readback can also disable the amplifier inside the BSP.
        applied_volume_ = -1;
        SetAmplifierLocked(false);
        ESP_LOGW(TAG, "Set volume %d: %s", output_volume_, esp_err_to_name(err));
        return false;
    }
    applied_volume_ = output_volume_;
    return true;
}

void CandisAudioCodec::SetOutputVolume(int volume) {
    std::lock_guard<std::mutex> lock(control_mutex_);
    AudioCodec::SetOutputVolume(std::clamp(volume, 0, 100));
    if (session_open_) {
        ApplyVolumeLocked();
    }
}

void CandisAudioCodec::SetInputGain(float gain) {
    if (gain != kMicGainDb) {
        ESP_LOGW(TAG, "BSP fixes microphone PGA gain at %.1f dB", kMicGainDb);
    }
}

void CandisAudioCodec::EnableInput(bool enable) {
    std::lock_guard<std::mutex> lock(control_mutex_);
    const bool active = enable && OpenSessionLocked() == ESP_OK;
    if (active != input_enabled_) {
        ++input_generation_;
        AudioCodec::EnableInput(active);
    }
}

void CandisAudioCodec::EnableOutput(bool enable) {
    if (!enable) {
        // The audio idle timer retries on its next tick. Never wait on its
        // task while an active writer is priming the PA or feeding DMA.
        std::unique_lock<std::mutex> lock(control_mutex_, std::try_to_lock);
        if (lock.owns_lock() && SetAmplifierLocked(false)) {
            AudioCodec::EnableOutput(false);
        }
        return;
    }
    std::lock_guard<std::mutex> lock(control_mutex_);
    AudioCodec::EnableOutput(OpenSessionLocked() == ESP_OK);
}

void CandisAudioCodec::ReportCaptureFailure(esp_err_t err, size_t received, size_t frames,
                                            const char* operation) {
    ++read_failures_;
    const int64_t now = esp_timer_get_time();
    if (now - last_failure_log_us_ < 1000000) {
        return;
    }
    last_failure_log_us_ = now;
    ESP_LOGW(TAG, "Capture %s failed: %s (%u/%u frames, %u failures so far)", operation,
             esp_err_to_name(err), unsigned(received), unsigned(frames), read_failures_);
}

int CandisAudioCodec::Read(int16_t* dest, int samples) {
    const uint32_t generation = input_generation_.load();
    // The application sizes its buffer as frames * input_channels(), so an odd count means
    // the channel layout changed under it.
    if ((generation & 1U) == 0 || samples <= 0 || (samples & 1) != 0) {
        return 0;
    }
    const int frames = samples / 2;
    if (frames > kMaxReadFrames) {
        return 0;
    }
    int copied = 0;
    int blocks_without_output = 0;
    while (copied < frames) {
        if (fusion_generation_ == generation) {
            const auto mic = voice_input_.Read(mic_scratch_ + copied, frames - copied);
            const auto reference =
                reference_input_.Read(reference_scratch_ + copied, frames - copied);
            if (mic != reference) {
                // The two streams have to stay aligned frame for frame; a mismatch means one
                // of them was reset and the pair is no longer a pair.
                fusion_generation_ = 0;
                ReportCaptureFailure(ESP_FAIL, 0, frames, "reference alignment");
                return 0;
            }
            if (mic) {
                copied += static_cast<int>(mic);
                blocks_without_output = 0;
            }
        }
        if (copied == frames) {
            break;
        }
        if (blocks_without_output * CandisVoiceInput::kBlockMs >= AUDIO_BLOCK_TIMEOUT_MS) {
            fusion_generation_ = 0;
            ReportCaptureFailure(ESP_ERR_TIMEOUT, 0, kReadBlockFrames, "rate conversion");
            return 0;
        }
        if (!ReadBlock(generation)) {
            return 0;
        }
        ++blocks_without_output;
    }
    if (generation != input_generation_.load()) {
        return 0;
    }
    // One microphone sample and one reference sample per frame, which is what the AFE's "MR"
    // input format expects.
    for (int i = 0; i < frames; ++i) {
        dest[2 * i] = mic_scratch_[i];
        dest[2 * i + 1] = reference_scratch_[i];
    }
    return samples;
}

bool CandisAudioCodec::ReadBlock(uint32_t generation) {
    constexpr size_t frames = kReadBlockFrames;
    const auto& app = Application::GetInstance();
    const auto state = app.GetDeviceState();
    // The offline record/play test and a live conversation both need the capture level,
    // so the one-second RMS line runs in either state.
    const bool observing = state == kDeviceStateAudioTesting || state == kDeviceStateListening;
    int16_t* pcm = rx_block_ + CandisMicrophones::kPrefix * kChannels;
    // The ADC and DAC reference share a wire frame. A scheduler delay between reads
    // does not change their alignment or start a new input session.
    const bool restart = fusion_generation_ != generation;
    if (restart) {
        for (size_t dropped = 0; dropped < kRxRingFrames; dropped += kBlockFrames) {
            size_t drained = 0;
            if (pcm_io_.Read(pcm, reference_block_, kBlockFrames, &drained, 0) != ESP_OK ||
                drained != kBlockFrames) {
                break;
            }
        }
    }
    size_t received = 0;
    const esp_err_t err =
        pcm_io_.Read(pcm, reference_block_, frames, &received, AUDIO_BLOCK_TIMEOUT_MS);
    // AudioCodec::InputData treats any positive count as a complete vector.
    // Reject an incomplete DMA block before the resampler or AFE consumes it.
    if (err != ESP_OK || received != frames) {
        fusion_generation_ = 0;
        last_test_read_us_ = 0;
        ReportCaptureFailure(err, received, frames);
        vTaskDelay(1);  // BSP can reject an RX claim immediately.
        return false;
    }
    if (generation != input_generation_.load()) {
        fusion_generation_ = 0;
        last_test_read_us_ = 0;
        return false;
    }
    if (restart) {
        if (!voice_input_.Reset()) {
            ReportCaptureFailure(ESP_FAIL, 0, frames, "rate converter init");
            return false;
        }
        if (!reference_input_.Reset()) {
            ReportCaptureFailure(ESP_FAIL, 0, frames, "reference converter init");
            return false;
        }
        microphones_.Reset(rx_block_);
        was_playing_ = false;
        probe_lines_ = 0;
        probe_frames_ = 0;
        fusion_generation_ = generation;
    }
    const bool playing = echo_reference_.Playing(reference_block_, restart);
    microphones_.Mix(rx_block_, fused_block_, playing, CandisVoiceDefaults::kMicrophone,
                     CandisVoiceDefaults::kTargetFloorRms, CandisVoiceDefaults::kMaxMicGain);
    const int offset = echo_reference_.Align(
        fused_block_, reference_block_,
        48 * (CandisVoiceDefaults::kAutomaticDelay ? -CandisVoiceDefaults::kLeadMs
                                                   : CandisVoiceDefaults::kDelayMs));
    if constexpr (CandisVoiceDefaults::kReferencePercent != 100) {
        for (auto& sample : reference_block_) {
            sample = std::clamp(int(sample) * CandisVoiceDefaults::kReferencePercent / 100, -32768,
                                32767);
        }
    }
    voice_input_.SetDenoise(CandisVoiceDefaults::kIdleDenoise && !playing);
    if (!voice_input_.Feed(fused_block_)) {
        fusion_generation_ = 0;
        last_test_read_us_ = 0;
        ReportCaptureFailure(ESP_FAIL, 0, frames, "rate conversion");
        return false;
    }
    if (playing && !was_playing_) {
        ESP_LOGI(TAG, "AEC hardware reference DACR, offset %d native frames, mic gain %.2f", offset,
                 microphones_.gain());
    }
    was_playing_ = playing;
    if (!reference_input_.Feed(reference_block_)) {
        fusion_generation_ = 0;
        last_test_read_us_ = 0;
        ReportCaptureFailure(ESP_FAIL, 0, frames, "reference conversion");
        return false;
    }
    // The per-capsule line below only runs while a conversation or the offline test needs
    // it. A wake word that never fires has to be diagnosed in idle too, so the level that
    // actually reaches the AFE is printed for a bounded number of seconds per session.
    probe_frames_ += frames;
    if (probe_lines_ < kProbeLines && probe_frames_ >= CANDIS_AUDIO_RATE) {
        probe_frames_ -= CANDIS_AUDIO_RATE;
        ++probe_lines_;
        ESP_LOGI(TAG, "level probe %u/%u: fused=%.1f gain=%.2f floor=%.1f voice=%.1f lag=%d",
                 probe_lines_, kProbeLines, microphones_.rms(), microphones_.gain(),
                 microphones_.floor(), voice_input_.last_frame_rms(), microphones_.lag());
    }
    if (observing && app.GetDeviceState() == state) {
        const int64_t now = esp_timer_get_time();
        if (!last_test_read_us_ || generation != test_generation_ ||
            now - last_test_read_us_ > AUDIO_BLOCK_TIMEOUT_MS * 1000) {
            mic_levels_ = {};
            skip_test_frames_ = kRxRingFrames;
        }
        test_generation_ = generation;
        last_test_read_us_ = now;
        const size_t skip = std::min(skip_test_frames_, frames);
        skip_test_frames_ -= skip;
        mic_levels_.Observe(pcm + skip * kChannels, frames - skip, microphones_.lag());
    } else {
        last_test_read_us_ = 0;
    }
    return true;
}

int CandisAudioCodec::Write(const int16_t* data, int samples) {
    int written = 0;
    while (written < samples) {
        std::lock_guard<std::mutex> lock(control_mutex_);
        if (!output_enabled_ || !ApplyVolumeLocked() || !SetAmplifierLocked(output_volume_ > 0)) {
            break;
        }
        const int frames = std::min(samples - written, kBlockFrames);
        size_t sent = 0;
        const auto err =
            pcm_io_.Write(amplifier_on_ ? data + written : nullptr, frames,
                          CandisVoiceDefaults::kPlaybackPercent, &sent, AUDIO_BLOCK_TIMEOUT_MS);
        written += static_cast<int>(sent);
        // On partial progress the next block starts at the first unsent sample.
        if (!sent || (err != ESP_OK && err != ESP_ERR_TIMEOUT)) {
            ESP_LOGW(TAG, "Speaker DMA: %s (%d/%d samples)", esp_err_to_name(err), written,
                     samples);
            break;
        }
    }
    return written;
}
