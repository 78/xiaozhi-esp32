"""MindBuddy MAX98357A speaker test image (MINDBUDDY_SPEAKER_TEST)."""
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main" / "boards" / "mindbuddy-esp32-s3"
BASE_CODEC = ROOT / "main" / "audio" / "codecs" / "no_audio_codec.cc"
TEST_CODEC = BOARD / "mindbuddy_speaker_test_codec.cc"


def _body(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


class SpeakerTestImageTests(unittest.TestCase):
    def test_switch_is_off_for_normal_firmware(self):
        config = (BOARD / "config.h").read_text(encoding="utf-8")
        self.assertRegex(config, r"#define MINDBUDDY_SPEAKER_TEST 0\b")

    def test_codec_selected_only_by_the_switch(self):
        board = (BOARD / "mindbuddy-esp32-s3.cc").read_text(encoding="utf-8")
        self.assertRegex(board, r"#if MINDBUDDY_SPEAKER_TEST\s*\n\s*static MindBuddySpeakerTestCodec audio_codec\(")
        self.assertRegex(board, r'#if MINDBUDDY_SPEAKER_TEST\s*\n#include "mindbuddy_speaker_test_codec.h"')

    def test_write_scales_volume_exactly_like_the_base(self):
        base = _body(BASE_CODEC.read_text(encoding="utf-8"), "int NoAudioCodec::Write(")
        test = _body(TEST_CODEC.read_text(encoding="utf-8"), "int MindBuddySpeakerTestCodec::Write(")
        for line in (
            "std::lock_guard<std::mutex> lock(data_if_mutex_);",
            "int32_t volume_factor = pow(double(output_volume_) / 100.0, 2) * 65536;",
            "int64_t temp = int64_t(data[i]) * volume_factor;",
        ):
            self.assertIn(line, base)
            self.assertIn(line, test)
        self.assertIn("int64_t temp = int64_t(data[i]) * volume_factor;", test)
        for line in ("value = INT32_MAX;", "value = INT32_MIN;", "value = static_cast<int32_t>(temp);"):
            self.assertIn(line, test)
        for line in ("buffer[i] = INT32_MAX;", "buffer[i] = INT32_MIN;",
                     "buffer[i] = static_cast<int32_t>(temp);"):
            self.assertIn(line, base)
        self.assertNotIn("ESP_ERROR_CHECK", test)

    def test_every_sample_goes_to_both_slots(self):
        source = TEST_CODEC.read_text(encoding="utf-8")
        test = _body(source, "int MindBuddySpeakerTestCodec::Write(")
        self.assertIn("buffer[i * kSlots] = value;      // left", test)
        self.assertIn("buffer[i * kSlots + 1] = value;  // right", test)
        self.assertIn("const size_t frame_bytes = kSlots * sizeof(int32_t);", test)
        self.assertIn("i2s_channel_write(tx_handle_, buffer, samples * frame_bytes,", test)
        self.assertIn("bytes_written != samples * frame_bytes", test)
        self.assertIn("return bytes_written / frame_bytes;", test)
        header = (BOARD / "mindbuddy_speaker_test_codec.h").read_text(encoding="utf-8")
        self.assertIn("kSlots = 2", header)

    def test_tx_reconfigured_to_stereo_with_same_timing(self):
        source = TEST_CODEC.read_text(encoding="utf-8")
        ctor = _body(source, "MindBuddySpeakerTestCodec::MindBuddySpeakerTestCodec(")
        self.assertIn("I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)", ctor)
        self.assertIn("slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;", ctor)
        self.assertIn("i2s_channel_reconfig_std_slot(tx_handle_, &slot_cfg)", ctor)
        self.assertNotIn("rx_handle_", source)  # microphone channel untouched

    def test_stereo_frame_model(self):
        # Model of the packing: n mono samples -> 2n int32 words, L == R.
        samples = [0, 8192, -8192, 32767, -32768]
        factor = int((60 / 100.0) ** 2 * 65536)
        words = []
        for s in samples:
            v = max(min(s * factor, 2**31 - 1), -2**31)
            words += [v, v]
        self.assertEqual(len(words) * 4, len(samples) * 8)
        self.assertTrue(all(words[i] == words[i + 1] for i in range(0, len(words), 2)))

    def test_tone_uses_the_tts_entry_point_once(self):
        source = TEST_CODEC.read_text(encoding="utf-8")
        tone = _body(source, "void MindBuddySpeakerTestCodec::PlayTone(")
        self.assertIn("OutputData(pcm);", tone)
        self.assertNotIn("SetOutputVolume", source)  # never persisted to NVS
        task = _body(source, "void MindBuddySpeakerTestCodec::DiagnosticTask(")
        self.assertEqual(task.count("PlayTone()"), 1)
        self.assertNotIn("PlayTone", task[task.index("for (;;)"):])

    def test_tone_parameters(self):
        header = (BOARD / "mindbuddy_speaker_test_codec.h").read_text(encoding="utf-8")
        self.assertIn("kToneHz = 1000", header)
        self.assertIn("kToneMs = 500", header)
        self.assertIn("int Write(const int16_t* data, int samples) override;", header)
        self.assertIn("class MindBuddySpeakerTestCodec : public NoAudioCodecSimplex", header)

    def test_playback_volume_is_20_and_not_persisted(self):
        header = (BOARD / "mindbuddy_speaker_test_codec.h").read_text(encoding="utf-8")
        self.assertIn("kPlaybackVolume = 20;", header)
        self.assertIn("kToneVolume = 60;", header)
        source = TEST_CODEC.read_text(encoding="utf-8")
        start = _body(source, "void MindBuddySpeakerTestCodec::Start(")
        base_start = start.index("NoAudioCodecSimplex::Start();")
        self.assertGreater(start.index("output_volume_ = kPlaybackVolume;"), base_start)
        self.assertNotIn("SetOutputVolume", source)

    def test_tone_task_does_not_block_startup(self):
        source = TEST_CODEC.read_text(encoding="utf-8")
        start = _body(source, "void MindBuddySpeakerTestCodec::Start(")
        self.assertIn("xTaskCreate(DiagnosticTask", start)
        self.assertNotIn("PlayTone", start)


if __name__ == "__main__":
    unittest.main()
