"""EmoteDisplay::SetStatus must surface unmapped status strings (issue #2508).

Runs the real method body against host-side mocks so that dropping the
forwarding fallback is caught by a test instead of on a device.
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


class EmoteStatusForwardingTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++ compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "emote_status_forwarding.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "emote_status_forwarding"
            compiled = subprocess.run(
                compiler + ["-std=c++17", str(source), "-o", str(executable)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_known_and_unmapped_statuses_reach_the_emote_display(self):
        method = definition(
            (ROOT / "main/display/emote_display.cc").read_text(encoding="utf-8"),
            "void EmoteDisplay::SetStatus(",
        )
        platform = r'''
            #include <cassert>
            #include <cstddef>
            #include <cstring>
            #include <string>

            #define TAG "HostEmote"
            #define ESP_LOGI(...) ((void)0)
            #define ESP_LOGW(...) ((void)0)
            #define ESP_LOGE(...) ((void)0)

            using std::strlen;

            typedef void* emote_handle_t;
            enum emote_mgr_evt_t {
                EMOTE_MGR_EVT_LISTEN,
                EMOTE_MGR_EVT_IDLE,
                EMOTE_MGR_EVT_SPEAK,
                EMOTE_MGR_EVT_SET,
                EMOTE_MGR_EVT_SYS,
            };

            namespace Lang::Strings {
            const char* LISTENING = "Listening";
            const char* STANDBY = "Standby";
            const char* SPEAKING = "Speaking";
            const char* ERROR = "Error";
            }

            static int g_calls = 0;
            static emote_mgr_evt_t g_last_event = EMOTE_MGR_EVT_SYS;
            static std::string g_last_msg;

            static void emote_set_event_msg(emote_handle_t, emote_mgr_evt_t event, const char* msg) {
                ++g_calls;
                g_last_event = event;
                g_last_msg = msg != nullptr ? msg : "";
            }

            struct EmoteDisplay {
                emote_handle_t emote_handle_ = reinterpret_cast<emote_handle_t>(0x1);
                void SetStatus(const char* const status);
            };
        '''
        checks = r'''
            static void reset() {
                g_calls = 0;
                g_last_msg.clear();
                g_last_event = EMOTE_MGR_EVT_SYS;
            }

            int main() {
                EmoteDisplay display;

                // Known states keep their dedicated emote events.
                reset();
                display.SetStatus(Lang::Strings::LISTENING);
                assert(g_calls == 1 && g_last_event == EMOTE_MGR_EVT_LISTEN && g_last_msg.empty());

                reset();
                display.SetStatus(Lang::Strings::STANDBY);
                assert(g_calls == 1 && g_last_event == EMOTE_MGR_EVT_IDLE);

                reset();
                display.SetStatus(Lang::Strings::SPEAKING);
                assert(g_calls == 1 && g_last_event == EMOTE_MGR_EVT_SPEAK);

                reset();
                display.SetStatus(Lang::Strings::ERROR);
                assert(g_calls == 1 && g_last_event == EMOTE_MGR_EVT_SET);

                // Regression for #2508: an unmapped status must be surfaced as a
                // SYS message instead of being silently dropped.
                reset();
                display.SetStatus("Registering network");
                assert(g_calls == 1 && g_last_event == EMOTE_MGR_EVT_SYS);
                assert(g_last_msg == "Registering network");

                reset();
                display.SetStatus("Checking for a new version");
                assert(g_calls == 1 && g_last_event == EMOTE_MGR_EVT_SYS);
                assert(g_last_msg == "Checking for a new version");

                // Empty, null, or an uninitialised handle must not emit an event.
                reset();
                display.SetStatus("");
                assert(g_calls == 0);

                reset();
                display.SetStatus(nullptr);
                assert(g_calls == 0);

                reset();
                display.emote_handle_ = nullptr;
                display.SetStatus("Idle");
                assert(g_calls == 0);
            }
        '''
        self.compile_and_run(textwrap.dedent(platform) + method + textwrap.dedent(checks))


if __name__ == "__main__":
    unittest.main()
