"""MindBuddy speaker (MAX98357A) and microphone (INMP441) I2S wiring."""
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main" / "boards" / "mindbuddy-esp32-s3"
BASE_CODEC = ROOT / "main" / "audio" / "codecs" / "no_audio_codec.cc"

MIC = {"AUDIO_I2S_MIC_GPIO_SCK": 4, "AUDIO_I2S_MIC_GPIO_WS": 5, "AUDIO_I2S_MIC_GPIO_DIN": 6}
SPEAKER = {"AUDIO_I2S_SPK_GPIO_BCLK": 15, "AUDIO_I2S_SPK_GPIO_LRCK": 16,
           "AUDIO_I2S_SPK_GPIO_DOUT": 7}
CODEC_ARGS = ("AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE, AUDIO_I2S_SPK_GPIO_BCLK, "
              "AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT, AUDIO_I2S_MIC_GPIO_SCK, "
              "AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN")


def _gpio_defines(text):
    return {name: int(num) for name, num in
            re.findall(r"#define\s+(\w+)\s+GPIO_NUM_(\d+)", text)}


class MindBuddyAudioPinTests(unittest.TestCase):
    def setUp(self):
        self.pins = _gpio_defines((BOARD / "config.h").read_text(encoding="utf-8"))

    def test_microphone_and_speaker_pins(self):
        for name, gpio in {**MIC, **SPEAKER}.items():
            self.assertEqual(self.pins.get(name), gpio, name)

    def test_audio_pins_do_not_overlap_other_functions(self):
        audio = [self.pins[name] for name in {**MIC, **SPEAKER}]
        self.assertEqual(len(audio), len(set(audio)))
        others = {name: gpio for name, gpio in self.pins.items()
                  if name not in MIC and name not in SPEAKER}
        for name, gpio in others.items():
            self.assertNotIn(gpio, audio, name)

    def test_sample_rates(self):
        config = (BOARD / "config.h").read_text(encoding="utf-8")
        self.assertRegex(config, r"#define AUDIO_INPUT_SAMPLE_RATE 16000")
        self.assertRegex(config, r"#define AUDIO_OUTPUT_SAMPLE_RATE 24000")

    def test_default_build_uses_simplex_codec_with_speaker_pins(self):
        board = (BOARD / "mindbuddy-esp32-s3.cc").read_text(encoding="utf-8")
        default = board[board.index("#else", board.index("GetAudioCodec")):]
        default = default[:default.index("#endif")]
        self.assertIn("static MindBuddySpeakerCodec audio_codec(", default)
        self.assertEqual(" ".join(default.split()).count(" ".join(CODEC_ARGS.split())), 1)

    def test_board_does_not_mute_the_speaker(self):
        for path in BOARD.glob("*.cc"):
            if path.name == "mindbuddy_speaker_test_codec.cc":
                continue  # test image only; restores the output state it changes
            text = path.read_text(encoding="utf-8")
            for call in ("EnableOutput(", "SetOutputVolume("):
                self.assertNotIn(call, text, path.name)

    def test_simplex_codec_uses_separate_tx_and_rx_channels(self):
        source = BASE_CODEC.read_text(encoding="utf-8")
        start = source.index("NoAudioCodecSimplex::NoAudioCodecSimplex(int input_sample_rate")
        body = source[start:source.index("Simplex channels created", start)]
        self.assertIn("i2s_new_channel(&chan_cfg, &tx_handle_, nullptr)", body)
        self.assertIn("i2s_new_channel(&chan_cfg, nullptr, &rx_handle_)", body)
        self.assertIn(".id = XIAOZHI_I2S_PORT(0)", body)
        self.assertIn("chan_cfg.id = XIAOZHI_I2S_PORT(1)", body)
        self.assertIn(".slot_mode = I2S_SLOT_MODE_MONO", body)
        self.assertIn("std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;", body)

    def test_speaker_audio_is_in_the_left_slot_only(self):
        # ESP32-S3 (I2S HW v2) copies mono data to both slots only for
        # I2S_STD_SLOT_BOTH; the simplex TX uses I2S_STD_SLOT_LEFT.
        source = BASE_CODEC.read_text(encoding="utf-8")
        start = source.index("NoAudioCodecSimplex::NoAudioCodecSimplex(int input_sample_rate")
        body = source[start:source.index("Simplex channels created", start)]
        self.assertIn(".slot_mask = I2S_STD_SLOT_LEFT,", body)
        readme = (BOARD / "README.md").read_text(encoding="utf-8")
        self.assertIn("puts mono in the left slot only", readme)
        self.assertIn("same sample in the left and right slot", readme)

    def test_write_scaling_does_not_clip(self):
        # NoAudioCodec::Write: out = sample * (volume / 100)^2 * 65536 as int32.
        for volume in (30, 60, 70, 90, 100):
            factor = int((volume / 100.0) ** 2 * 65536)
            for sample in (32767, -32768, 26753, 8192):
                self.assertLessEqual(abs(sample * factor), 2**31, (volume, sample))
        self.assertEqual(int(1.0 * 65536) * 1000, 1000 << 16)  # volume 100 = int16 << 16

    def test_write_applies_volume_and_sends_to_i2s(self):
        source = BASE_CODEC.read_text(encoding="utf-8")
        write = source[source.index("int NoAudioCodec::Write("):]
        write = write[:write.index("\n}\n")]
        self.assertIn("output_volume_", write)
        self.assertIn("i2s_channel_write(tx_handle_", write)


if __name__ == "__main__":
    unittest.main()
