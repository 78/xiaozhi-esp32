"""Exercise the real DeviceStateMachine transition rules on the host.

The state machine is pure logic (atomic + listeners), so the real method
bodies are extracted and compiled against mocks. This locks down the legal
transition table, the self-transition no-op, and listener behaviour.
"""

import os
import shlex
import shutil
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path

from test_startup_wake_word_hint import definition


ROOT = Path(__file__).resolve().parents[2]


class DeviceStateMachineTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++ compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "device_state_machine.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "device_state_machine"
            compiled = subprocess.run(
                compiler + ["-std=c++17", str(source), "-o", str(executable)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_transition_table_self_noop_and_listeners(self):
        source = (ROOT / "main/device_state_machine.cc").read_text(encoding="utf-8")
        platform = r'''
            #include <algorithm>
            #include <atomic>
            #include <cassert>
            #include <cstring>
            #include <functional>
            #include <mutex>
            #include <string>
            #include <utility>
            #include <vector>

            #define TAG "HostStateMachine"
            #define ESP_LOGI(...) ((void)0)
            #define ESP_LOGW(...) ((void)0)

            enum DeviceState {
                kDeviceStateUnknown,
                kDeviceStateStarting,
                kDeviceStateWifiConfiguring,
                kDeviceStateIdle,
                kDeviceStateConnecting,
                kDeviceStateListening,
                kDeviceStateSpeaking,
                kDeviceStateNotifying,
                kDeviceStateUpgrading,
                kDeviceStateActivating,
                kDeviceStateAudioTesting,
                kDeviceStateFatalError,
            };

            static const char* const STATE_STRINGS[] = {
                "unknown", "starting", "wifi_configuring", "idle", "connecting",
                "listening", "speaking", "notifying", "upgrading", "activating",
                "audio_testing", "fatal_error", "invalid_state",
            };

            class DeviceStateMachine {
            public:
                using StateCallback = std::function<void(DeviceState, DeviceState)>;

                DeviceStateMachine() {}

                DeviceState GetState() const { return current_state_.load(); }
                bool TransitionTo(DeviceState new_state);
                bool CanTransitionTo(DeviceState target) const;
                int AddStateChangeListener(StateCallback callback);
                void RemoveStateChangeListener(int listener_id);
                static const char* GetStateName(DeviceState state);

            private:
                std::atomic<DeviceState> current_state_{kDeviceStateUnknown};
                std::vector<std::pair<int, StateCallback>> listeners_;
                int next_listener_id_{0};
                std::mutex mutex_;

                bool IsValidTransition(DeviceState from, DeviceState to) const;
                void NotifyStateChange(DeviceState old_state, DeviceState new_state);
            };
        '''
        methods = ""
        for signature in (
            "const char* DeviceStateMachine::GetStateName(",
            "bool DeviceStateMachine::IsValidTransition(",
            "bool DeviceStateMachine::CanTransitionTo(",
            "bool DeviceStateMachine::TransitionTo(",
            "int DeviceStateMachine::AddStateChangeListener(",
            "void DeviceStateMachine::RemoveStateChangeListener(",
            "void DeviceStateMachine::NotifyStateChange(",
        ):
            methods += definition(source, signature)
        checks = r'''
            int main() {
                DeviceStateMachine sm;
                assert(sm.GetState() == kDeviceStateUnknown);

                // From the initial state only "starting" is reachable.
                assert(sm.CanTransitionTo(kDeviceStateStarting));
                assert(!sm.CanTransitionTo(kDeviceStateIdle));
                assert(!sm.TransitionTo(kDeviceStateIdle));
                assert(sm.GetState() == kDeviceStateUnknown);

                std::vector<std::pair<int, int>> events;
                int id = sm.AddStateChangeListener([&](DeviceState o, DeviceState n) {
                    events.emplace_back(static_cast<int>(o), static_cast<int>(n));
                });

                // Unknown -> Starting succeeds and notifies once.
                assert(sm.TransitionTo(kDeviceStateStarting));
                assert(sm.GetState() == kDeviceStateStarting);
                assert(events.size() == 1);
                assert(events[0].first == kDeviceStateUnknown);
                assert(events[0].second == kDeviceStateStarting);

                // Re-entering the same state is a no-op (no notification).
                assert(sm.TransitionTo(kDeviceStateStarting));
                assert(events.size() == 1);

                // Invalid transition leaves state and listeners untouched.
                assert(!sm.TransitionTo(kDeviceStateIdle));
                assert(sm.GetState() == kDeviceStateStarting);
                assert(events.size() == 1);

                // Walk a normal lifecycle.
                assert(sm.TransitionTo(kDeviceStateWifiConfiguring));
                assert(sm.TransitionTo(kDeviceStateAudioTesting));
                assert(sm.TransitionTo(kDeviceStateWifiConfiguring));
                assert(sm.TransitionTo(kDeviceStateActivating));
                assert(sm.TransitionTo(kDeviceStateIdle));
                assert(sm.TransitionTo(kDeviceStateListening));
                assert(sm.TransitionTo(kDeviceStateSpeaking));
                assert(sm.TransitionTo(kDeviceStateListening));
                assert(sm.TransitionTo(kDeviceStateIdle));

                // Notifying only returns to idle.
                assert(sm.TransitionTo(kDeviceStateNotifying));
                assert(!sm.TransitionTo(kDeviceStateSpeaking));
                assert(sm.TransitionTo(kDeviceStateIdle));

                // After removing the listener, transitions no longer notify it.
                size_t before = events.size();
                sm.RemoveStateChangeListener(id);
                assert(sm.TransitionTo(kDeviceStateConnecting));
                assert(events.size() == before);

                // Removing an unknown id is harmless, and a new listener works.
                sm.RemoveStateChangeListener(9999);
                int id2 = sm.AddStateChangeListener([&](DeviceState, DeviceState) {
                    events.emplace_back(-1, -1);
                });
                assert(sm.TransitionTo(kDeviceStateIdle));
                assert(events.back().first == -1 && events.back().second == -1);
                sm.RemoveStateChangeListener(id2);

                // State names are mapped for every reachable state.
                assert(std::strcmp(DeviceStateMachine::GetStateName(kDeviceStateIdle), "idle") == 0);
                assert(std::strcmp(DeviceStateMachine::GetStateName(kDeviceStateFatalError),
                                   "fatal_error") == 0);
            }
        '''
        self.compile_and_run(textwrap.dedent(platform) + methods + textwrap.dedent(checks))


if __name__ == "__main__":
    unittest.main()
