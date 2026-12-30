"""Local voice command registration, runtime toggle, and idle-only gating."""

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
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#define TAG "TestApp"
#define ESP_LOGI(tag, fmt, ...) ((void)0)
#define ESP_LOGW(tag, fmt, ...) ((void)0)
#define ESP_LOGD(tag, fmt, ...) ((void)0)

#include "audio/voice_command.h"
#include "device_state.h"

struct FakeAudioService {
    std::vector<VoiceCommandSpec> last_specs;
    int set_calls = 0;
    std::string last_toggle_name;
    bool last_toggle_enabled = false;

    void SetVoiceCommands(const std::vector<VoiceCommandSpec>& commands) {
        last_specs = commands;
        ++set_calls;
    }

    void SetVoiceCommandEnabled(const std::string& name, bool enabled) {
        last_toggle_name = name;
        last_toggle_enabled = enabled;
        for (auto& cmd : last_specs) {
            if (cmd.name == name) {
                cmd.enabled = enabled;
                break;
            }
        }
    }
};

class Application {
public:
    DeviceState state_ = kDeviceStateIdle;
    std::mutex mutex_;
    std::vector<VoiceCommand> voice_commands_;
    FakeAudioService audio_service_;

    DeviceState GetDeviceState() const { return state_; }
    void AddVoiceCommand(VoiceCommand command);
    void RemoveVoiceCommand(const std::string& name);
    void SetVoiceCommandEnabled(const std::string& name, bool enabled);
    void SyncVoiceCommands(bool skip_if_empty = false);
    bool HasVoiceCommands();
    static bool IsLocalVoiceCommandState(DeviceState state);
    void HandleVoiceCommand(const std::string& name);
};

'''

SCENARIOS = r'''
int main() {
    Application app;

    // Empty sync with skip_if_empty=true is a no-op (zero overhead for boards without commands).
    app.SyncVoiceCommands(true);
    assert(app.audio_service_.set_calls == 0);

    // Empty name is ignored.
    app.AddVoiceCommand({.name = "", .pronunciation = "zuo xia"});
    assert(app.audio_service_.set_calls == 0);

    int sit_count = 0;
    int forward_count = 0;
    app.AddVoiceCommand({
        .name = "sit_down",
        .pronunciation = "S IH T D AW N",
        .sensitivity_offset = -0.25f,
        .callback = [&]() { ++sit_count; },
    });
    app.AddVoiceCommand({
        .name = "forward",
        .pronunciation = "qian jin",
        .callback = [&]() { ++forward_count; },
    });
    assert(app.audio_service_.last_specs.size() == 2);
    assert(app.audio_service_.last_specs[0].name == "sit_down");
    assert(app.audio_service_.last_specs[0].sensitivity_offset == -0.25f);
    assert(app.audio_service_.last_specs[1].sensitivity_offset == 0.0f);

    // Coarse sensitivity presets (kLow / kNormal / kHigh) combine cleanly with fine offset.
    app.AddVoiceCommand({
        .name = "high_cmd",
        .pronunciation = "pa xia",
        .sensitivity = VoiceCommandSensitivity::kHigh,
        .sensitivity_offset = -0.35f,
    });
    app.AddVoiceCommand({
        .name = "low_cmd",
        .pronunciation = "guan bi deng",
        .sensitivity = VoiceCommandSensitivity::kLow,
    });
    assert(app.audio_service_.last_specs[2].sensitivity_offset == -1.50f);
    assert(app.audio_service_.last_specs[3].sensitivity_offset == 0.35f);
    app.RemoveVoiceCommand("high_cmd");
    app.RemoveVoiceCommand("low_cmd");
    assert(app.audio_service_.last_specs.size() == 2);

    // Idle and offline standby states execute registered callbacks.
    app.state_ = kDeviceStateStarting;
    app.HandleVoiceCommand("sit_down");
    assert(sit_count == 1);
    app.state_ = kDeviceStateWifiConfiguring;
    app.HandleVoiceCommand("sit_down");
    assert(sit_count == 2);
    app.state_ = kDeviceStateIdle;
    app.HandleVoiceCommand("sit_down");
    assert(sit_count == 3);

    // Active AI chat, activation, upgrading, and audio testing states block local voice commands.
    for (DeviceState busy : {kDeviceStateConnecting, kDeviceStateListening,
                             kDeviceStateSpeaking, kDeviceStateNotifying,
                             kDeviceStateActivating, kDeviceStateUpgrading,
                             kDeviceStateAudioTesting}) {
        app.state_ = busy;
        app.HandleVoiceCommand("sit_down");
    }
    assert(sit_count == 3);

    // Disabling a command prevents execution even in idle, and propagates to AudioService.
    app.state_ = kDeviceStateIdle;
    app.SetVoiceCommandEnabled("sit_down", false);
    assert(app.audio_service_.last_toggle_name == "sit_down");
    assert(!app.audio_service_.last_toggle_enabled);
    app.HandleVoiceCommand("sit_down");
    assert(sit_count == 3);

    // Re-enabling restores execution.
    app.SetVoiceCommandEnabled("sit_down", true);
    app.HandleVoiceCommand("sit_down");
    assert(sit_count == 4);

    // Re-registering an existing name replaces in-place without duplicating.
    int sit_v2 = 0;
    app.AddVoiceCommand({
        .name = "sit_down",
        .pronunciation = "zuo xia",
        .callback = [&]() { ++sit_v2; },
    });
    assert(app.audio_service_.last_specs.size() == 2);
    app.HandleVoiceCommand("sit_down");
    assert(sit_count == 4 && sit_v2 == 1);

    // Removing a command syncs updated list and prevents subsequent dispatch.
    app.RemoveVoiceCommand("forward");
    assert(app.audio_service_.last_specs.size() == 1);
    app.HandleVoiceCommand("forward");
    assert(forward_count == 0);
    return 0;
}
'''


class VoiceCommandTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++23 compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "voice_commands.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "voice_commands"
            compiled = subprocess.run(
                compiler + [
                    "-std=c++23",
                    f"-I{ROOT / 'main'}",
                    str(source),
                    "-o",
                    str(executable),
                ],
                capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_voice_command_lifecycle_and_idle_gating(self):
        app_src = (ROOT / "main/application.cc").read_text(encoding="utf-8")
        methods = "\n".join(
            definition(app_src, signature)
            for signature in (
                "void Application::AddVoiceCommand(VoiceCommand command)",
                "void Application::RemoveVoiceCommand(const std::string& name)",
                "void Application::SetVoiceCommandEnabled(const std::string& name, bool enabled)",
                "void Application::SyncVoiceCommands(bool skip_if_empty)",
                "bool Application::HasVoiceCommands()",
                "bool Application::IsLocalVoiceCommandState(DeviceState state)",
                "void Application::HandleVoiceCommand(const std::string& name)",
            )
        )
        self.compile_and_run(PRELUDE + methods + SCENARIOS)

    def test_state_listener_gates_local_commands_to_standby_states(self):
        app_src = (ROOT / "main/application.cc").read_text(encoding="utf-8")
        self.assertIn(
            "audio_service_.SetLocalCommandsActive(IsLocalVoiceCommandState(new_state));",
            app_src,
        )


if __name__ == "__main__":
    unittest.main()
