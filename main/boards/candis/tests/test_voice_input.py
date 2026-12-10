"""Exercise Candis stream framing with the resolved ESP component API headers."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


BOARD = Path(__file__).resolve().parents[1]
COMPONENTS = BOARD.parents[2] / "managed_components"


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class VoiceInputTests(unittest.TestCase):
    def exercise(self, denoise):
        effects = COMPONENTS / "espressif__esp_audio_effects/include"
        sr = COMPONENTS / "espressif__esp-sr/include/esp32s31"
        for header in (effects / "esp_ae_rate_cvt.h", sr / "esp_ns.h"):
            self.assertTrue(header.is_file(), f"build Candis first to resolve {header.name}")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            (path / "sdkconfig.h").write_text(f"#define CONFIG_CANDIS_MIC_WEBRTC_NS {int(denoise)}\n")
            (path / "esp_log.h").write_text(
                "#define ESP_LOGI(tag, ...) ((void)(tag))\n"
                "#define ESP_LOGW(tag, ...) ((void)(tag))\n"
            )
            exe = path / "voice-input"
            subprocess.run([
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", tmp, "-I", str(BOARD),
                "-I", str(effects), "-I", str(sr), str(BOARD / "candis_voice_input.cc"),
                str(BOARD / "tests/voice_input_host.cc"), "-o", str(exe),
            ], check=True)
            subprocess.run([str(exe)], check=True)

    def test_voice_stream_with_ns(self):
        self.exercise(True)

    def test_voice_stream_without_ns(self):
        self.exercise(False)
