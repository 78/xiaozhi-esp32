"""Configurable digital input gain for NoAudioCodec.

Verifies that:
- Default NoAudioCodec input scaling is 18 dB (scale 2048), bit-exact with >> 13.
- SetInputGain(dB) scales I2S 32-bit samples accurately (including 24 dB ~>> 12,
  0 dB == >> 16, and -6 dB == >> 17), clamps to [-24, 36] dB, ignores non-finite
  inputs, and never overflows int64 at INT32_MIN/INT32_MAX.
- NoAudioCodecSimplexPdm resets input_gain_ to 0.0f (unity) and keeps its linear
  gain semantics isolated from the dB scale.
"""

import os
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def definition(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def anon_namespace(source):
    start = source.index("namespace {")
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


PRELUDE = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#define TAG "NoAudioCodecTest"
#define ESP_OK 0
#define portMAX_DELAY 0xFFFFFFFFu
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)

using esp_err_t = int;
struct FakeRxChannel {
    const void* data = nullptr;
    size_t bytes = 0;
    esp_err_t status = ESP_OK;
};
using i2s_chan_handle_t = FakeRxChannel*;

static esp_err_t i2s_channel_read(i2s_chan_handle_t handle, void* dest, size_t size,
                                  size_t* bytes_read, uint32_t) {
    if (handle->status != ESP_OK) {
        *bytes_read = 0;
        return handle->status;
    }
    size_t copy_bytes = std::min(size, handle->bytes);
    std::memcpy(dest, handle->data, copy_bytes);
    *bytes_read = copy_bytes;
    return ESP_OK;
}

class AudioCodec {
public:
    virtual ~AudioCodec() = default;
    virtual void SetInputGain(float gain) { input_gain_ = gain; }
    float input_gain() const { return input_gain_; }
protected:
    i2s_chan_handle_t rx_handle_ = nullptr;
    float input_gain_ = 0.0f;
};

class NoAudioCodec : public AudioCodec {
public:
    static constexpr float kDefaultInputGainDb = 18.0f;
    static constexpr int32_t kDefaultInputGainScale = 2048;

    NoAudioCodec();
    std::atomic<int32_t> input_gain_scale_{kDefaultInputGainScale};

    void SetRxHandle(i2s_chan_handle_t rx) { rx_handle_ = rx; }
    int32_t GainScale() const { return input_gain_scale_.load(std::memory_order_relaxed); }

    void SetInputGain(float gain) override;
    virtual int Read(int16_t* dest, int samples);
};

class NoAudioCodecSimplexPdm : public NoAudioCodec {
public:
    NoAudioCodecSimplexPdm() { input_gain_ = 0.0f; }
    void SetInputGain(float gain) override;
    int Read(int16_t* dest, int samples) override;
};

'''


SCENARIOS = r'''
static int16_t Shift13(int32_t raw) {
    int32_t value = raw >> 13;
    return (value > INT16_MAX) ? INT16_MAX : (value < -INT16_MAX) ? -INT16_MAX : static_cast<int16_t>(value);
}

int main() {
    // 1. Default scale (2048, ~18 dB) must be bit-exact with >> 13 across
    // positive, negative, odd, near-rail, and extreme int32 samples.
    {
        NoAudioCodec codec;
        assert(codec.input_gain() == 18.0f);
        assert(codec.GainScale() == 2048);

        const std::vector<int32_t> raw = {
            0,
            1,
            -1,
            8191,
            -8191,
            8192,
            -8192,
            12345678,
            -12345678,
            (INT16_MAX << 13),
            -(INT16_MAX << 13),
            (INT16_MAX << 13) + 8192,
            -(INT16_MAX << 13) - 8192,
            INT32_MAX,
            INT32_MIN,
        };
        FakeRxChannel rx{raw.data(), raw.size() * sizeof(int32_t), ESP_OK};
        codec.SetRxHandle(&rx);

        std::vector<int16_t> out(raw.size(), 0);
        assert(codec.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        for (size_t i = 0; i < raw.size(); ++i) {
            assert(out[i] == Shift13(raw[i]));
        }
    }

    // 2. Explicit dB gain overrides: 24 dB (~>> 12), 18 dB (~>> 13), 0 dB (>> 16), -6 dB (>> 17).
    {
        NoAudioCodec codec;
        const std::vector<int32_t> raw = {
            1000 << 16,
            -(1000 << 16),
            1000 << 13,
            -(1000 << 13),
        };
        FakeRxChannel rx{raw.data(), raw.size() * sizeof(int32_t), ESP_OK};
        codec.SetRxHandle(&rx);
        std::vector<int16_t> out(raw.size(), 0);

        // 24 dB -> scale = 4057 (~>> 12, +6 dB above default)
        codec.SetInputGain(24.0f);
        assert(codec.input_gain() == 24.0f);
        assert(codec.GainScale() == 4057);
        assert(codec.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        // 1000 * 4057 / 256 = 15847.65 -> 15847; negative arithmetic shift -> -15848
        assert(out[0] == 15847);
        assert(out[1] == -15848);

        // 18 dB -> scale = 2033 (within 0.06 dB of >> 13)
        codec.SetInputGain(18.0f);
        assert(codec.input_gain() == 18.0f);
        assert(codec.GainScale() == 2033);
        assert(codec.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        assert(out[0] == 7941);
        assert(out[1] == -7942);
        assert(out[2] == 992);
        assert(out[3] == -993);

        // 0 dB must equal exact >> 16 (scale = 256).
        codec.SetInputGain(0.0f);
        assert(codec.input_gain() == 0.0f);
        assert(codec.GainScale() == 256);
        assert(codec.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        assert(out[0] == 1000);
        assert(out[1] == -1000);

        // -6 dB -> scale = 128 (exact >> 17, half amplitude).
        codec.SetInputGain(-6.0f);
        assert(codec.GainScale() == 128);
        assert(codec.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        assert(out[0] == 500);
        assert(out[1] == -500);
    }

    // 3. Clamping at [-24, 36] dB, non-finite rejection, and extreme int32 safety.
    {
        NoAudioCodec codec;
        codec.SetInputGain(-100.0f);
        assert(codec.input_gain() == -24.0f);
        assert(codec.GainScale() == 16);

        codec.SetInputGain(100.0f);
        assert(codec.input_gain() == 36.0f);
        assert(codec.GainScale() == 16153);

        const std::vector<int32_t> extremes = {INT32_MAX, INT32_MIN};
        FakeRxChannel rx{extremes.data(), extremes.size() * sizeof(int32_t), ESP_OK};
        codec.SetRxHandle(&rx);
        std::vector<int16_t> out(2, 0);
        assert(codec.Read(out.data(), 2) == 2);
        assert(out[0] == INT16_MAX);
        assert(out[1] == -INT16_MAX);

        // Non-finite inputs must be ignored without altering gain or scale.
        codec.SetInputGain(24.0f);
        const int32_t expected_scale = codec.GainScale();
        codec.SetInputGain(std::numeric_limits<float>::quiet_NaN());
        codec.SetInputGain(std::numeric_limits<float>::infinity());
        codec.SetInputGain(-std::numeric_limits<float>::infinity());
        assert(codec.input_gain() == 24.0f);
        assert(codec.GainScale() == expected_scale);
    }

    // 4. PDM subclass keeps linear gain semantics and default unity (0.0f).
    {
        NoAudioCodecSimplexPdm pdm;
        assert(pdm.input_gain() == 0.0f);

        const std::vector<int16_t> raw = {0, 1000, -1000, 10000, -10000};
        FakeRxChannel rx{raw.data(), raw.size() * sizeof(int16_t), ESP_OK};
        pdm.SetRxHandle(&rx);

        std::vector<int16_t> out(raw.size(), 0);
        assert(pdm.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        for (size_t i = 0; i < raw.size(); ++i) {
            assert(out[i] == raw[i]);
        }

        pdm.SetInputGain(4.0f);
        assert(pdm.input_gain() == 4.0f);
        assert(pdm.Read(out.data(), static_cast<int>(out.size())) == static_cast<int>(raw.size()));
        assert(out[0] == 0);
        assert(out[1] == 4000);
        assert(out[2] == -4000);
        assert(out[3] == INT16_MAX);
        assert(out[4] == -INT16_MAX);
    }

    return 0;
}
'''


class NoAudioCodecGainTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++23 compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "no_audio_codec_gain.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "no_audio_codec_gain"
            compiled = subprocess.run(
                compiler + ["-std=c++23", str(source), "-o", str(executable)],
                capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_input_gain_scaling_clamping_and_pdm_isolation(self):
        codec = (ROOT / "main/audio/codecs/no_audio_codec.cc").read_text(encoding="utf-8")
        parts = [
            anon_namespace(codec),
            definition(codec, "NoAudioCodec::NoAudioCodec()"),
            definition(codec, "void NoAudioCodec::SetInputGain(float gain)"),
            definition(codec, "int NoAudioCodec::Read(int16_t* dest, int samples)"),
            definition(codec, "void NoAudioCodecSimplexPdm::SetInputGain(float gain)"),
            definition(codec, "int NoAudioCodecSimplexPdm::Read(int16_t* dest, int samples)"),
        ]
        self.compile_and_run(PRELUDE + "\n\n".join(parts) + "\n" + SCENARIOS)

    def test_defaults_and_pdm_constructor_unity_gain(self):
        header = (ROOT / "main/audio/codecs/no_audio_codec.h").read_text(encoding="utf-8")
        codec = (ROOT / "main/audio/codecs/no_audio_codec.cc").read_text(encoding="utf-8")
        self.assertRegex(header, r"kDefaultInputGainDb\s*=\s*18\.0f")
        self.assertRegex(header, r"kDefaultInputGainScale\s*=\s*2048")
        pdm_ctor = definition(
            codec,
            "NoAudioCodecSimplexPdm::NoAudioCodecSimplexPdm(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk, gpio_num_t spk_ws, gpio_num_t spk_dout, i2s_std_slot_mask_t spk_slot_mask, gpio_num_t mic_sck, gpio_num_t mic_din)",
        )
        self.assertRegex(pdm_ctor, r"input_gain_\s*=\s*0\.0f;")


if __name__ == "__main__":
    unittest.main()
