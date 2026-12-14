"""MindBuddy pre-conversion (32-bit I2S) microphone diagnostics."""
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main" / "boards" / "mindbuddy-esp32-s3"
BASE_CODEC = ROOT / "main" / "audio" / "codecs" / "no_audio_codec.cc"
MIC_CODEC = BOARD / "mindbuddy_mic_codec.cc"
BOARD_SOURCE = BOARD / "mindbuddy-esp32-s3.cc"

CONVERSION = (
    "int32_t value = bit32_buffer[i] >> 12;",
    "dest[i] = (value > INT16_MAX) ? INT16_MAX : (value < -INT16_MAX) ? -INT16_MAX : (int16_t)value;",
)


def _function_body(text, signature):
    start = text.index(signature)
    return text[start: text.index("\n}\n", start)]


def _host_compiler():
    configured = os.environ.get("CXX")
    if configured:
        return shlex.split(configured)
    for name in ("c++", "g++", "clang++"):
        if shutil.which(name):
            return [name]
    return None


class MicCodecWiringTests(unittest.TestCase):
    def setUp(self):
        self.base = _function_body(
            BASE_CODEC.read_text(encoding="utf-8"), "int NoAudioCodec::Read("
        )
        self.read = _function_body(
            MIC_CODEC.read_text(encoding="utf-8"), "int MindBuddyMicCodec::Read("
        )

    def test_base_conversion_is_unchanged(self):
        for line in CONVERSION:
            self.assertIn(line, self.base)

    def test_override_converts_exactly_like_the_base_read(self):
        for line in CONVERSION:
            self.assertIn(line, self.read)
        self.assertIn("constexpr uint32_t kReadTimeoutMs = 200;", self.read)
        self.assertIn(
            "i2s_channel_read(rx_handle_, bit32_buffer.data(), samples * sizeof(int32_t), "
            "&bytes_read, kReadTimeoutMs) != ESP_OK",
            self.read,
        )
        self.assertIn("samples = bytes_read / sizeof(int32_t);", self.read)

    def test_measurement_does_not_touch_the_output(self):
        # Stats read the raw word and the converted sample; dest is only
        # written by the unchanged conversion line.
        self.assertEqual(self.read.count("dest[i] ="), 1)
        self.assertIn("stats_.Add(bit32_buffer[i], dest[i])", self.read)

    def test_override_matches_the_base_signature(self):
        header = (BOARD / "mindbuddy_mic_codec.h").read_text(encoding="utf-8")
        self.assertIn("class MindBuddyMicCodec : public NoAudioCodecSimplex", header)
        self.assertIn("int Read(int16_t* dest, int samples) override;", header)

    def test_codec_is_only_selected_for_the_custom_wake_word_build(self):
        board = BOARD_SOURCE.read_text(encoding="utf-8")
        self.assertRegex(
            board,
            r"#elif defined\(CONFIG_USE_CUSTOM_WAKE_WORD\)\s*\n\s*static MindBuddyMicCodec audio_codec\(",
        )
        self.assertRegex(board, r"#else\s*\n(\s*//.*\n)*\s*static MindBuddySpeakerCodec audio_codec\(")
        self.assertRegex(
            board, r'#ifdef CONFIG_USE_CUSTOM_WAKE_WORD\s*\n#include "mindbuddy_mic_codec.h"'
        )

    def test_report_fields(self):
        source = MIC_CODEC.read_text(encoding="utf-8")
        for field in ("raw32 min=", "max=", "pre24 rms=", "post rms=", "clipped=",
                      "lowbyte_nonzero="):
            self.assertIn(field, source)
        header = (BOARD / "mindbuddy_mic_codec.h").read_text(encoding="utf-8")
        self.assertIn("kReportIntervalUs = 2000000", header)


@unittest.skipUnless(_host_compiler(), "requires a host C++ compiler")
class Pcm32StatsTests(unittest.TestCase):
    def test_statistics(self):
        driver = r"""
            #include <cassert>
            #include <cstdint>
            #include "pcm32_stats.h"

            static int16_t Convert(int32_t raw) {
                int32_t value = raw >> 12;
                return (value > INT16_MAX) ? INT16_MAX
                       : (value < -INT16_MAX) ? -INT16_MAX : (int16_t)value;
            }

            int main() {
                Pcm32Stats stats;
                Pcm32Stats::Snapshot empty = stats.Take();
                assert(empty.samples == 0 && empty.pre24_rms == 0 && empty.post_rms == 0);
                assert(empty.raw_min == 0 && empty.raw_max == 0);

                // 24-bit value 1600 left-aligned: raw = 1600 << 8, post = 1600 >> 4 = 100.
                const int32_t a = 1600 * 256;
                const int32_t b = -1600 * 256;
                stats.Add(a, Convert(a));
                stats.Add(b, Convert(b));
                Pcm32Stats::Snapshot s = stats.Take();
                assert(s.samples == 2);
                assert(s.raw_min == b && s.raw_max == a);
                assert(s.pre24_rms == 1600 && s.post_rms == 100);
                assert(s.clipped == 0 && s.lowbyte_nonzero == 0);
                assert(stats.Take().samples == 0);  // Take() resets

                // Full-scale words clip after >>12 and count; low byte is detected.
                const int32_t hi = INT32_MAX;          // low byte 0xFF
                const int32_t lo = INT32_MIN;          // low byte 0x00
                const int32_t odd = (1000 << 8) | 0x5;  // low byte 0x05
                stats.Add(hi, Convert(hi));
                stats.Add(lo, Convert(lo));
                stats.Add(odd, Convert(odd));
                Pcm32Stats::Snapshot c = stats.Take();
                assert(c.clipped == 2);
                assert(c.lowbyte_nonzero == 2);
                assert(c.raw_min == INT32_MIN && c.raw_max == INT32_MAX);

                // Many full-scale samples: 64-bit sums must not overflow.
                for (int i = 0; i < 100000; ++i) {
                    stats.Add(INT32_MIN, Convert(INT32_MIN));
                }
                Pcm32Stats::Snapshot big = stats.Take();
                assert(big.samples == 100000);
                assert(big.pre24_rms == 8388608);
                assert(big.post_rms == 32767);
                return 0;
            }
        """
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "driver.cc"
            executable = Path(tmp) / "driver"
            source.write_text(driver, encoding="utf-8")
            subprocess.run(
                _host_compiler()
                + ["-std=c++17", "-Wall", "-Werror", "-I", str(BOARD), str(source),
                   "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
