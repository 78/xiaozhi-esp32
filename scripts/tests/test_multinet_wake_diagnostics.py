"""MultiNet custom wake-word diagnostics and detector-specific noise suppression."""
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "main" / "audio" / "engines" / "afe_audio_engine.cc"
CUSTOM = ROOT / "main" / "audio" / "wake_words" / "custom_wake_word.cc"


def _host_compiler():
    configured = os.environ.get("CXX")
    if configured:
        return shlex.split(configured)
    for name in ("c++", "g++", "clang++"):
        if shutil.which(name):
            return [name]
    return None


class NoiseSuppressionSelectionTests(unittest.TestCase):
    def setUp(self):
        self.engine = ENGINE.read_text(encoding="utf-8")

    def test_webrtc_ns_is_skipped_for_the_multinet_detector(self):
        # NS stays a MindBuddy-only option and is never applied to MultiNet input.
        self.assertRegex(
            self.engine,
            r"const bool use_webrtc_ns\s*=\s*AFE_USE_WEBRTC_NS\s*&&\s*"
            r"wake_detector_\s*!=\s*WakeDetector::kMultiNet;",
        )
        self.assertIn("afe_config->ns_init = use_webrtc_ns;", self.engine)
        self.assertNotRegex(self.engine, r"afe_config->ns_init\s*=\s*true;")

    def test_detector_is_chosen_before_the_afe_is_configured(self):
        detector = self.engine.index("wake_detector_ = WakeDetector::kMultiNet;")
        ns = self.engine.index("const bool use_webrtc_ns")
        self.assertLess(detector, ns)

    def test_ns_log_reports_the_effective_setting(self):
        self.assertIn('use_webrtc_ns ? "WebRTC" : "off"', self.engine)


class DiagnosticsWiringTests(unittest.TestCase):
    def setUp(self):
        self.engine = ENGINE.read_text(encoding="utf-8")
        self.custom = CUSTOM.read_text(encoding="utf-8")

    def test_processed_level_is_measured_on_the_exact_feedmono_buffer(self):
        body = self.engine[self.engine.index("void AfeAudioEngine::HandleWakeWordResult"):]
        body = body[: body.index("\n}\n")]
        measure = body.index("diag_processed_.Add(result->data, samples, 1)")
        feed = body.index("custom_wake_word_->FeedMono(result->data, samples)")
        self.assertLess(measure, feed)

    def test_raw_level_is_measured_on_mic_input_before_the_afe(self):
        body = self.engine[self.engine.index("void AfeAudioEngine::Feed("):]
        body = body[: body.index("\n}\n")]
        self.assertIn("diag_raw_", body)
        self.assertLess(body.index("diag_raw_"), body.index("afe_iface_->feed("))

    def test_diagnostics_only_run_for_multinet_on_mindbuddy(self):
        self.assertRegex(
            self.engine,
            r"#if defined\(CONFIG_BOARD_TYPE_MINDBUDDY_ESP32_S3\)\s*\n"
            r"#define AFE_WAKE_DIAGNOSTICS 1",
        )
        self.assertIn("wake_detector_ == WakeDetector::kMultiNet", self.engine)

    def test_report_interval_is_two_seconds_and_counters_reset(self):
        self.assertIn("kWakeDiagIntervalUs = 2000000", self.engine)
        self.assertIn("TakeDiagnostics(", self.engine)
        self.assertRegex(self.custom, r"diag_chunks_\.exchange\(0\)")
        self.assertRegex(self.custom, r"diag_detections_\.exchange\(0\)")
        self.assertRegex(self.custom, r"diag_timeouts_\.exchange\(0\)")

    def test_multinet_counters_follow_detect_results(self):
        self.assertRegex(self.custom, r"diag_chunks_\.fetch_add\(1")
        detected = self.custom.index("mn_state == ESP_MN_STATE_DETECTED")
        timeout = self.custom.index("mn_state == ESP_MN_STATE_TIMEOUT")
        self.assertLess(detected, self.custom.index("diag_detections_.fetch_add(1"))
        self.assertLess(timeout, self.custom.index("diag_timeouts_.fetch_add(1"))

    def test_report_includes_dc_ac_min_max(self):
        report = self.engine[self.engine.index("void AfeAudioEngine::ReportWakeDiagnostics"):]
        report = report[: report.index("\n}\n")]
        for field in ("dc=", "ac=", "min=", "max=", "dc%%="):
            self.assertGreaterEqual(report.count(field), 2, field)
        # Existing fields are kept.
        for field in ("raw rms=", "fed rms=", "peak=", "chunks=", "detections=", "timeouts="):
            self.assertIn(field, report)

    def test_meter_uses_a_signed_64_bit_sum(self):
        meter = (ENGINE.parent / "pcm_level_meter.h").read_text(encoding="utf-8")
        self.assertRegex(meter, r"int64_t sum_ = 0;")

    def test_no_per_frame_logging_in_feed_paths(self):
        body = self.engine[self.engine.index("void AfeAudioEngine::Feed("):]
        body = body[: body.index("\n}\n")]
        self.assertNotIn("ESP_LOG", body)


@unittest.skipUnless(_host_compiler(), "requires a host C++ compiler")
class PcmLevelMeterTests(unittest.TestCase):
    def test_rms_peak_and_reset(self):
        driver = r"""
            #include <cassert>
            #include <cstdint>
            #include "pcm_level_meter.h"

            int main() {
                PcmLevelMeter meter;
                PcmLevelMeter::Snapshot empty = meter.Take();
                assert(empty.samples == 0 && empty.rms == 0 && empty.peak == 0);

                const int16_t mono[] = {1000, -1000, 1000, -1000};
                meter.Add(mono, 4, 1);
                const int16_t stereo[] = {-32768, 7, 0, 7};  // channel 0 only
                meter.Add(stereo, 4, 2);
                PcmLevelMeter::Snapshot s = meter.Take();
                assert(s.samples == 6);
                assert(s.peak == 32768);
                // sqrt((4 * 1000^2 + 32768^2) / 6) = 13402.4
                assert(s.rms >= 13401 && s.rms <= 13403);
                assert(s.min == -32768 && s.max == 1000);
                assert(meter.Take().samples == 0);  // Take() resets

                // Empty interval: no division by zero, everything zero.
                PcmLevelMeter::Snapshot none = meter.Take();
                assert(none.dc == 0 && none.ac_rms == 0 && none.dc_percent == 0);
                assert(none.min == 0 && none.max == 0);

                // Pure constant offset: all DC, no AC (rounding must not go negative).
                const int16_t offset[] = {5000, 5000, 5000, 5000, 5000, 5000, 5000, 5000};
                for (int i = 0; i < 1000; ++i) {
                    meter.Add(offset, 8, 1);
                }
                PcmLevelMeter::Snapshot dc = meter.Take();
                assert(dc.dc == 5000 && dc.rms == 5000 && dc.ac_rms == 0);
                assert(dc.dc_percent == 100);
                assert(dc.min == 5000 && dc.max == 5000);

                // Symmetric signal: no DC, all AC.
                const int16_t ac[] = {3000, -3000, 3000, -3000};
                meter.Add(ac, 4, 1);
                PcmLevelMeter::Snapshot sym = meter.Take();
                assert(sym.dc == 0 && sym.ac_rms == 3000 && sym.dc_percent == 0);
                assert(sym.min == -3000 && sym.max == 3000);

                // Offset plus variation: dc 1000, ac 3000, dc share 1/10 of power.
                const int16_t mixed[] = {4000, -2000, 4000, -2000};
                meter.Add(mixed, 4, 1);
                PcmLevelMeter::Snapshot mix = meter.Take();
                assert(mix.dc == 1000 && mix.ac_rms == 3000 && mix.dc_percent == 10);

                // Negative offset keeps its sign.
                const int16_t neg[] = {-1200, -1200};
                meter.Add(neg, 2, 1);
                assert(meter.Take().dc == -1200);
                return 0;
            }
        """
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "driver.cc"
            executable = Path(tmp) / "driver"
            source.write_text(driver, encoding="utf-8")
            subprocess.run(
                _host_compiler()
                + ["-std=c++17", "-Wall", "-Werror", "-I", str(ENGINE.parent),
                   str(source), "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
