"""MindBuddy final firmware: production speaker output and breathing animation."""
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main" / "boards" / "mindbuddy-esp32-s3"
BASE_CODEC = ROOT / "main" / "audio" / "codecs" / "no_audio_codec.cc"
SPEAKER = BOARD / "mindbuddy_speaker_codec.cc"
DISPLAY = BOARD / "mindbuddy_display.cc"


def _read(path):
    return path.read_text(encoding="utf-8")


def _body(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


class ProductionSpeakerTests(unittest.TestCase):
    def setUp(self):
        self.source = _read(SPEAKER)
        self.header = _read(BOARD / "mindbuddy_speaker_codec.h")

    def test_normal_build_uses_the_stereo_codec(self):
        board = _read(BOARD / "mindbuddy-esp32-s3.cc")
        select = board[board.index("GetAudioCodec"):]
        select = select[:select.index("return &audio_codec;")]
        default = select[select.index("#else"):select.index("#endif")]
        self.assertIn("static MindBuddySpeakerCodec audio_codec(", default)
        self.assertNotIn("NoAudioCodecSimplex audio_codec(", select)

    def test_test_switch_is_off(self):
        self.assertRegex(_read(BOARD / "config.h"), r"#define MINDBUDDY_SPEAKER_TEST 0\b")

    def test_same_timing_with_both_slots(self):
        ctor = _body(self.source, "MindBuddySpeakerCodec::MindBuddySpeakerCodec(")
        self.assertIn(
            "I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)",
            ctor)
        self.assertIn("slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;", ctor)
        self.assertIn("i2s_channel_reconfig_std_slot(tx_handle_, &slot_cfg)", ctor)
        self.assertNotIn("rx_handle_", self.source)

    def test_write_matches_base_scaling_and_fills_both_slots(self):
        base = _body(_read(BASE_CODEC), "int NoAudioCodec::Write(")
        write = _body(self.source, "int MindBuddySpeakerCodec::Write(")
        for line in ("std::lock_guard<std::mutex> lock(data_if_mutex_);",
                     "int32_t volume_factor = pow(double(output_volume_) / 100.0, 2) * 65536;",
                     "int64_t temp = int64_t(data[i]) * volume_factor;"):
            self.assertIn(line, base)
            self.assertIn(line, write)
        self.assertIn("buffer[i * kSlots] = value;      // left", write)
        self.assertIn("buffer[i * kSlots + 1] = value;  // right", write)
        self.assertIn("samples * frame_bytes", write)
        self.assertIn("return bytes_written / frame_bytes;", write)
        self.assertIn("kSlots = 2", self.header)

    def test_no_diagnostics_in_production(self):
        for marker in ("Tone", "kToneHz", "write_calls_", "kPlaybackVolume", "xTaskCreate"):
            self.assertNotIn(marker, self.source)
            self.assertNotIn(marker, self.header)

    def test_default_volume_only_applies_without_a_saved_value(self):
        self.assertIn("kDefaultVolume = 25;", self.header)
        ctor = _body(self.source, "MindBuddySpeakerCodec::MindBuddySpeakerCodec(")
        self.assertIn("output_volume_ = kDefaultVolume;", ctor)
        self.assertNotIn("SetOutputVolume", self.source)  # nothing written to NVS
        # No Start() override: AudioCodec::Start() still loads the saved volume.
        self.assertNotIn("MindBuddySpeakerCodec::Start", self.source)
        self.assertNotIn("void Start()", self.header)

    def test_no_extra_gain_or_processing(self):
        write = _body(self.source, "int MindBuddySpeakerCodec::Write(")
        code = "\n".join(line.split("//")[0] for line in write.splitlines())
        self.assertEqual(code.count("volume_factor"), 2)  # declared once, used once


class BreathingAnimationTests(unittest.TestCase):
    def setUp(self):
        self.display = _read(DISPLAY)
        self.header = _read(BOARD / "mindbuddy_display.h")

    def test_schedule(self):
        self.assertIn("kBreathInhaleMs = 4000;", self.header)
        self.assertIn("kBreathPauseMs = 1500;", self.header)
        self.assertIn("kBreathExhaleMs = 5500;", self.header)
        self.assertIn("kBreathDefaultRounds = 3;", self.header)
        self.assertIn("kBreathMaxRounds = 5;", self.header)

    def test_phase_labels(self):
        self.assertIn('{"Breathe In", "Hold", "Breathe Out", "Well Done"}', self.display)
        self.assertIn('"Round %d of %d"', self.display)
        self.assertIn('"Completed"', self.display)

    def test_breath_model(self):
        # Python model of BreathAt(): eased in, held, eased out; times exact.
        import math

        def ease(p):
            return (1 - math.cos(math.pi * min(max(p, 0), 1000) / 1000)) * 500

        def breath_at(pos, inhale=4000, hold=1500, exhale=5500):
            if pos < inhale:
                return 0, ease(pos * 1000 // inhale)
            if pos < inhale + hold:
                return 1, 1000
            out = min(pos - inhale - hold, exhale)
            return 2, 1000 - ease(out * 1000 // exhale)

        self.assertEqual(breath_at(0), (0, 0))
        self.assertEqual(breath_at(3999)[0], 0)
        self.assertEqual(breath_at(4000), (1, 1000))
        self.assertEqual(breath_at(5499), (1, 1000))
        self.assertEqual(breath_at(5500)[0], 2)
        self.assertAlmostEqual(breath_at(10999)[1], 0, delta=1)
        previous = -1
        for pos in range(0, 4000, 33):  # monotonic growth, no jumps over 3 %
            value = breath_at(pos)[1]
            self.assertGreaterEqual(value, previous)
            if previous >= 0:
                self.assertLess(value - previous, 30)
            previous = value

    def test_frame_timer_lifecycle(self):
        setup = _body(self.display, "void MindBuddyDisplay::SetupUI(")
        self.assertIn("breath_frame_timer_ = lv_timer_create(BreathFrameCallback, kBreathFrameMs, this);", setup)
        self.assertIn("lv_timer_pause(breath_frame_timer_);", setup)
        start = _body(self.display, "void MindBuddyDisplay::StartBreathingLocked(")
        self.assertIn("lv_timer_resume(breath_frame_timer_);", start)
        update = _body(self.display, "bool MindBuddyDisplay::UpdateBreathing(")
        self.assertIn("lv_timer_pause(breath_frame_timer_);", update)
        destructor = _body(self.display, "MindBuddyDisplay::~MindBuddyDisplay(")
        self.assertIn("lv_timer_delete(breath_frame_timer_);", destructor)
        frame = _body(self.display, "void MindBuddyDisplay::UpdateBreathFrame(")
        self.assertNotIn("lv_obj_create", frame)
        self.assertNotIn("lv_label_set_text", frame)
        self.assertIn("kBreathFrameMs = 33;", self.display)

    def test_ring_redraws_only_on_change(self):
        ring = _body(self.display, "void MindBuddyDisplay::SetBreathRing(")
        self.assertIn("if (diameter != cur_ring_d_)", ring)
        self.assertIn("if (opa != cur_breath_eye_opa_)", ring)

    def test_mcp_tools_preserved(self):
        board = _read(BOARD / "mindbuddy-esp32-s3.cc")
        for tool in ("self.mindy.start_breathing_exercise", "self.mindy.stop_breathing_exercise",
                     "self.mindy.show_mood_check_in"):
            self.assertIn(tool, board)


if __name__ == "__main__":
    unittest.main()
