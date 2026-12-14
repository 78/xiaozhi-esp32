import os
import shlex
import shutil
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main" / "boards" / "mindbuddy-esp32-s3"

STOP_COMMANDS = [
    "Stop",
    "stop.",
    "STOP!",
    "Stop breathing",
    "Stop breathing, please.",
    "Please stop",
    "Okay, stop",
    "Mindy, stop",
    "Stop stop",
    "Stop the exercise",
    "Cancel exercise",
    "Cancel the exercise.",
    "Exit breathing",
    "Exit the breathing exercise",
    "Tama na",
    "Tama na po.",
    "Hunong",
    "Hunong na!",
    "  stop  ",
]

NOT_COMMANDS = [
    "",
    "   ",
    "Don't stop",
    "Do not stop",
    "I can't stop thinking about it",
    "I want to stop smoking",
    "Can we stop talking about work?",
    "Stop breathing so fast",
    "When does the exercise stop?",
    "Bus stop",
    "Stopped",
    "Stopping",
    "Nonstop",
    "Breathing",
    "Exercise",
    "Exit",
    "Cancel",
    "Cancel my appointment",
    "Tama",
    "Na",
    "Tama na ang ulan",
    "Hunong sa ulan",
    "I feel calm now",
    "How are you?",
    "停止",
]


def _host_compiler():
    configured = os.environ.get("CXX")
    if configured:
        return shlex.split(configured)
    for name in ("c++", "g++", "clang++"):
        if shutil.which(name):
            return [name]
    return None


@unittest.skipUnless(_host_compiler(), "requires a host C++ compiler")
class MindyVoiceCommandTests(unittest.TestCase):
    def test_breathing_stop_command_matching(self):
        def literal(text):
            return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'

        positives = ",\n".join(literal(text) for text in STOP_COMMANDS)
        negatives = ",\n".join(literal(text) for text in NOT_COMMANDS)
        driver = textwrap.dedent(
            """
            #include <cstdio>
            #include "mindy_voice_commands.h"

            static const char* kStop[] = {
            %s
            };
            static const char* kOther[] = {
            %s
            };

            int main() {
                int failures = 0;
                for (const char* text : kStop) {
                    if (!mindy::IsBreathingStopCommand(text)) {
                        std::printf("missed stop command: [%%s]\\n", text);
                        ++failures;
                    }
                }
                for (const char* text : kOther) {
                    if (mindy::IsBreathingStopCommand(text)) {
                        std::printf("false stop command: [%%s]\\n", text);
                        ++failures;
                    }
                }
                return failures == 0 ? 0 : 1;
            }
            """
        ) % (positives, negatives)

        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp)
            source = build_dir / "driver.cc"
            executable = build_dir / "driver"
            source.write_text(driver, encoding="utf-8")
            command = _host_compiler() + [
                "-std=c++17",
                "-Wall",
                "-Werror",
                "-I",
                str(BOARD),
                str(source),
                "-o",
                str(executable),
            ]
            subprocess.run(command, check=True, cwd=build_dir)
            result = subprocess.run(
                [str(executable)], cwd=build_dir, capture_output=True, text=True
            )
            self.assertEqual(result.returncode, 0, result.stdout)


class MindyVoiceStopWiringTests(unittest.TestCase):
    def test_stop_is_only_checked_while_breathing_is_active(self):
        source = (BOARD / "mindbuddy_display.cc").read_text(encoding="utf-8")
        self.assertIn(
            "breathing_active_ && mindy::IsBreathingStopCommand(text)", source
        )
        self.assertIn("Exercise stopped. That's okay.", source)


if __name__ == "__main__":
    unittest.main()
