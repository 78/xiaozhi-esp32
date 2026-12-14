#ifndef MINDBUDDY_MIC_CODEC_H
#define MINDBUDDY_MIC_CODEC_H

#include "codecs/no_audio_codec.h"
#include "pcm32_stats.h"

#include <vector>

// Diagnostic-only codec for the custom MultiNet ("Hey Mindy") build. It reads
// and converts microphone audio exactly like NoAudioCodec::Read() (same I2S
// read, ">> 12" and clamp) and additionally logs, every ~2 s, statistics of
// the 32-bit I2S words before conversion. I2S, GPIO and sample format are
// configured by NoAudioCodecSimplex unchanged.
class MindBuddyMicCodec : public NoAudioCodecSimplex {
public:
    using NoAudioCodecSimplex::NoAudioCodecSimplex;

protected:
    int Read(int16_t* dest, int samples) override;

private:
    static constexpr int64_t kReportIntervalUs = 2000000;

    std::vector<int32_t> bit32_buffer;  // reused; only the audio input task reads
    Pcm32Stats stats_;
    int64_t last_report_us_ = 0;

    void Report(int64_t now);
};

#endif  // MINDBUDDY_MIC_CODEC_H
