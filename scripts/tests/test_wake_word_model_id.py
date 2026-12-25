"""The startup-hint model id must follow the active wake-word detector.

With a model list carrying both a WakeNet and a MultiNet model, MultiNet takes
precedence; the hint must not advertise the WakeNet phrase then (review of
#2479: the exposed id matched CONFIG_WAKE_WORD_MODEL_ID while WakeNet was
inactive).
"""

import os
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


PRELUDE = r'''
#include <cassert>
#include <memory>
#include <string>
#include <vector>

enum class WakeDetector {
    kNone,
    kWakeNet,
    kMultiNet,
};

struct CustomWakeWord {
    std::vector<std::string> words;
    std::vector<std::string> GetWakeWords() const { return words; }
};

class AfeAudioEngine {
public:
    WakeDetector wake_detector_ = WakeDetector::kNone;
    std::string wake_word_model_name_;
    std::unique_ptr<CustomWakeWord> custom_wake_word_;
    std::vector<std::string> wake_words_;

    std::string GetWakeWordModelName() const;
    std::vector<std::string> GetWakeWords() const;
};

'''

SCENARIOS = r'''
int main() {
    AfeAudioEngine engine;
    engine.wake_word_model_name_ = "wn9_hiesp";

    // WakeNet selected: the id is exposed and matches the configured one.
    engine.wake_detector_ = WakeDetector::kWakeNet;
    assert(engine.GetWakeWordModelName() == "wn9_hiesp");

    // A model list with both a WakeNet and a MultiNet model selects MultiNet
    // (it takes precedence): the id must not be exposed, so the hint falls
    // back to the phrases MultiNet reports.
    engine.wake_detector_ = WakeDetector::kMultiNet;
    engine.custom_wake_word_ = std::make_unique<CustomWakeWord>();
    engine.custom_wake_word_->words = {"Xiao Tu Dou"};
    assert(engine.GetWakeWordModelName() == "");
    const auto words = engine.GetWakeWords();
    assert(words.size() == 1 && words[0] == "Xiao Tu Dou");

    // No active detector: nothing to advertise either.
    engine.custom_wake_word_.reset();
    engine.wake_detector_ = WakeDetector::kNone;
    assert(engine.GetWakeWordModelName() == "");
    return 0;
}
'''


class WakeWordModelIdTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++23 compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "wake_word_model_id.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "wake_word_model_id"
            compiled = subprocess.run(
                compiler + ["-std=c++23", str(source), "-o", str(executable)],
                capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_model_id_follows_the_active_detector(self):
        engine = (ROOT / "main/audio/engines/afe_audio_engine.cc").read_text()
        methods = "\n".join(
            definition(engine, signature)
            for signature in (
                "std::string AfeAudioEngine::GetWakeWordModelName() const",
                "std::vector<std::string> AfeAudioEngine::GetWakeWords() const",
            )
        )
        self.compile_and_run(PRELUDE + methods + SCENARIOS)


if __name__ == "__main__":
    unittest.main()
