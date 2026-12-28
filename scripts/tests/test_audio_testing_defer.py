"""Exercise the real audio-testing defer logic against host-side stubs."""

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


class AudioTestingDeferTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++23 compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "audio_testing_defer.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "audio_testing_defer"
            compiled = subprocess.run(
                compiler + ["-std=c++23", str(source), "-o", str(executable)],
                capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def build_driver(self):
        application = (ROOT / "main/application.cc").read_text()
        methods = "\n".join(
            definition(application, signature)
            for signature in (
                "void Application::HandlePlaybackDrainedEvent()",
                "void Application::StartAudioTesting()",
                "void Application::PlayAudioTestingCue()",
                "void Application::BeginAudioTestingRecording()",
                "void Application::StopAudioTesting()",
                "void Application::OnAudioTestingTick(uint32_t session)",
            )
        )
        return self.PRELUDE + methods + self.SCENARIOS

    PRELUDE = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#define TAG "HostApplication"
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)

constexpr int64_t AUDIO_TESTING_MIN_DURATION_MS = 2000;
constexpr int64_t AUDIO_TESTING_MAX_DURATION_MS = 10000;

enum DeviceState {
    kDeviceStateUnknown,
    kDeviceStateIdle,
    kDeviceStateWifiConfiguring,
    kDeviceStateAudioTesting,
    kDeviceStateListening,
};

namespace Lang {
namespace Sounds {
static const std::string_view OGG_POPUP = "OGG_POPUP";
}  // namespace Sounds
namespace Strings {
static const char* WIFI_CONFIG_MODE = "WIFI_CONFIG_MODE";
static const char* AUDIO_TEST_PLAYBACK = "AUDIO_TEST_PLAYBACK";
static const char* AUDIO_TEST_RECORDING = "AUDIO_TEST_RECORDING_%d";
}  // namespace Strings
}  // namespace Lang

struct Display {
    std::string status;
    std::string notification;
    void SetStatus(const std::string& text) { status = text; }
    void ShowNotification(const std::string& text, int) { notification = text; }
};

struct Board {
    Display display;
    static Board& GetInstance() {
        static Board board;
        return board;
    }
    Display* GetDisplay() { return &display; }
};

int64_t fake_time_us = 0;
int64_t esp_timer_get_time() { return fake_time_us; }
struct esp_timer_handle_t {};
esp_timer_handle_t* esp_timer_stop(esp_timer_handle_t*) { return nullptr; }
esp_timer_handle_t* esp_timer_start_periodic(esp_timer_handle_t*, uint64_t) {
    return nullptr;
}
esp_timer_handle_t* esp_timer_start_once(esp_timer_handle_t*, uint64_t) {
    return nullptr;
}

struct AudioServiceStub {
    bool playback_idle = true;
    bool output_drained = true;
    std::vector<std::string> played_sounds;
    std::vector<bool> testing_enabled;
    bool IsPlaybackIdle() { return playback_idle; }
    bool IsPlaybackOutputDrained() { return output_drained; }
    void PlaySound(const std::string_view& sound) {
        played_sounds.emplace_back(sound);
    }
    void EnableAudioTesting(bool enable) { testing_enabled.push_back(enable); }
};

struct NotifyPlayerStub {
    int drained_calls = 0;
    void OnPlaybackDrained() { drained_calls++; }
};

class Application {
public:
    AudioServiceStub audio_service_;
    NotifyPlayerStub notify_player_;
    esp_timer_handle_t* audio_testing_timer_handle_ = nullptr;
    esp_timer_handle_t* playback_drain_retry_timer_ = nullptr;
    std::atomic<uint32_t> audio_testing_session_{0};
    int64_t audio_testing_start_ms_ = 0;
    bool pending_audio_testing_start_ = false;
    bool pending_audio_testing_cue_ = false;
    bool audio_testing_replaying_ = false;
    bool pending_listening_start_ = false;
    int listening_starts = 0;

    DeviceState state = kDeviceStateWifiConfiguring;
    DeviceState GetDeviceState() { return state; }
    void SetDeviceState(DeviceState new_state) { state = new_state; }
    void StartListeningAudio() { listening_starts++; }

    void HandlePlaybackDrainedEvent();
    void StartAudioTesting();
    void PlayAudioTestingCue();
    void BeginAudioTestingRecording();
    void StopAudioTesting();
    void OnAudioTestingTick(uint32_t session);
};

'''

    SCENARIOS = r'''
void reset_display() {
    Board::GetInstance().display.status.clear();
    Board::GetInstance().display.notification.clear();
}

// Pressing the test button while the previous replay is still queued must not
// call PlaySound() on the main loop: the start defers to the drained event.
void test_start_while_replay_queued_defers_cue() {
    Application app;
    app.audio_service_.playback_idle = false;
    app.StartAudioTesting();
    assert(app.audio_service_.played_sounds.empty());
    assert(app.audio_service_.testing_enabled.empty());
    assert(app.GetDeviceState() == kDeviceStateAudioTesting);
    assert(app.pending_audio_testing_cue_);
    assert(!app.pending_audio_testing_start_);
    assert(Board::GetInstance().display.status == "AUDIO_TEST_PLAYBACK");
}

// First drained event plays the cue, the one after it starts recording.
void test_drained_plays_cue_then_next_drained_starts_recording() {
    Application app;
    app.audio_service_.playback_idle = false;
    app.StartAudioTesting();
    app.audio_service_.playback_idle = true;
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_service_.played_sounds.size() == 1);
    assert(app.audio_service_.played_sounds[0] == "OGG_POPUP");
    assert(app.audio_service_.testing_enabled.empty());
    assert(!app.pending_audio_testing_cue_);
    assert(app.pending_audio_testing_start_);
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_service_.testing_enabled.size() == 1);
    assert(app.audio_service_.testing_enabled[0] == true);
}

// The plain path is unchanged: idle playback starts with the cue immediately.
void test_start_with_idle_playback_plays_cue_immediately() {
    Application app;
    app.StartAudioTesting();
    assert(app.audio_service_.played_sounds.size() == 1);
    assert(app.pending_audio_testing_start_);
    assert(app.GetDeviceState() == kDeviceStateAudioTesting);
}

// A second button press during the deferred phase cancels the pending start.
void test_stop_during_deferred_start_cancels() {
    Application app;
    app.audio_service_.playback_idle = false;
    app.StartAudioTesting();
    app.StopAudioTesting();
    assert(app.GetDeviceState() == kDeviceStateWifiConfiguring);
    assert(!app.pending_audio_testing_cue_);
    assert(!app.pending_audio_testing_start_);
    app.audio_service_.playback_idle = true;
    app.HandlePlaybackDrainedEvent();
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_service_.played_sounds.empty());
    assert(app.audio_service_.testing_enabled.size() == 1);  // only the stop
    assert(app.audio_service_.testing_enabled[0] == false);
}

// Stopping while the cue plays must not begin recording on the next drain.
void test_stop_during_cue_phase_cancels() {
    Application app;
    app.StartAudioTesting();  // cue queued, recording armed behind it
    assert(app.pending_audio_testing_start_);
    app.StopAudioTesting();
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_service_.testing_enabled.size() == 1);  // only the stop
    assert(app.audio_service_.testing_enabled[0] == false);
}

// A queued countdown callback from the previous session must not stop the
// next session while it is still waiting for its cue (review point 1).
void test_stale_tick_does_not_stop_the_next_session() {
    Application app;
    app.StartAudioTesting();
    app.HandlePlaybackDrainedEvent();  // cue played, recording armed
    app.HandlePlaybackDrainedEvent();  // recording started
    const uint32_t first_session = app.audio_testing_session_;
    app.StopAudioTesting();
    // A new session starts while its cue is still pending.
    app.StartAudioTesting();
    assert(app.pending_audio_testing_start_);
    // A tick queued by the previous session runs now; once the device has been
    // up for 10 seconds it used to see elapsed > limit and stop the new test.
    fake_time_us += (AUDIO_TESTING_MAX_DURATION_MS + 5000) * 1000;
    app.OnAudioTestingTick(first_session);
    assert(app.GetDeviceState() == kDeviceStateAudioTesting);
    assert(app.pending_audio_testing_start_);
    // Ticks that run while the cue is pending are ignored even when they carry
    // the current session id: the recording timestamp is still zero.
    app.OnAudioTestingTick(app.audio_testing_session_);
    assert(app.GetDeviceState() == kDeviceStateAudioTesting);
    assert(app.pending_audio_testing_start_);
}

// The recording start waits for the speaker output to physically finish: the
// drained event can precede the end of the TX DMA (review point 2).
void test_recording_start_waits_for_the_speaker_output() {
    Application app;
    app.StartAudioTesting();  // cue queued behind nothing
    assert(app.pending_audio_testing_start_);
    app.audio_service_.output_drained = false;
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_service_.testing_enabled.empty());  // still waiting
    app.audio_service_.output_drained = true;
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_service_.testing_enabled.size() == 1);
    assert(app.audio_service_.testing_enabled[0] == true);
}

// Replay status follows real playback drain rather than a recording-duration timer (#2508).
void test_replay_status_follows_playback_drain() {
    Application app;
    fake_time_us = 5000 * 1000;
    app.StartAudioTesting();
    app.HandlePlaybackDrainedEvent();  // recording starts
    fake_time_us += 3000 * 1000;
    app.audio_service_.playback_idle = false;  // replay queued on stop
    app.StopAudioTesting();
    assert(app.GetDeviceState() == kDeviceStateWifiConfiguring);
    assert(app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "AUDIO_TEST_PLAYBACK");
    assert(Board::GetInstance().display.notification.empty());
    // Hardware output not yet drained: status remains AUDIO_TEST_PLAYBACK.
    app.audio_service_.playback_idle = true;
    app.audio_service_.output_drained = false;
    app.HandlePlaybackDrainedEvent();
    assert(app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "AUDIO_TEST_PLAYBACK");
    // Once playback drains, status returns to WIFI_CONFIG_MODE.
    app.audio_service_.output_drained = true;
    app.HandlePlaybackDrainedEvent();
    assert(!app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "WIFI_CONFIG_MODE");
}

// Cancelling a pending restart while replay is still active must keep AUDIO_TEST_PLAYBACK
// until the replay actually finishes (#2508).
void test_cancelling_pending_restart_keeps_replay_status_until_drain() {
    Application app;
    app.audio_testing_replaying_ = true;
    app.audio_service_.playback_idle = false;
    app.StartAudioTesting();
    assert(app.pending_audio_testing_cue_);
    app.StopAudioTesting();
    assert(app.GetDeviceState() == kDeviceStateWifiConfiguring);
    assert(app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "AUDIO_TEST_PLAYBACK");
    app.audio_service_.playback_idle = true;
    app.HandlePlaybackDrainedEvent();
    assert(!app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "WIFI_CONFIG_MODE");
}

// Short discarded recordings leave playback idle and return immediately to WIFI_CONFIG_MODE.
void test_short_discarded_recording_clears_status_immediately() {
    Application app;
    fake_time_us = 5000 * 1000;
    app.StartAudioTesting();
    app.HandlePlaybackDrainedEvent();  // recording starts
    fake_time_us += 500 * 1000;
    app.audio_service_.playback_idle = true;  // short recording discarded
    app.StopAudioTesting();
    assert(!app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "WIFI_CONFIG_MODE");
}

// Cancelling during the cue sound must not show AUDIO_TEST_PLAYBACK even if cue is still playing.
void test_cancelling_during_cue_does_not_show_replay_status() {
    Application app;
    app.StartAudioTesting();
    app.audio_service_.playback_idle = false;  // cue still playing
    app.StopAudioTesting();
    assert(!app.audio_testing_replaying_);
    assert(Board::GetInstance().display.status == "WIFI_CONFIG_MODE");
}

int main() {
    reset_display();
    test_replay_status_follows_playback_drain();
    reset_display();
    test_cancelling_pending_restart_keeps_replay_status_until_drain();
    reset_display();
    test_short_discarded_recording_clears_status_immediately();
    reset_display();
    test_cancelling_during_cue_does_not_show_replay_status();
    reset_display();
    test_stale_tick_does_not_stop_the_next_session();
    reset_display();
    test_recording_start_waits_for_the_speaker_output();
    reset_display();
    test_start_while_replay_queued_defers_cue();
    reset_display();
    test_drained_plays_cue_then_next_drained_starts_recording();
    reset_display();
    test_start_with_idle_playback_plays_cue_immediately();
    reset_display();
    test_stop_during_deferred_start_cancels();
    reset_display();
    test_stop_during_cue_phase_cancels();
    return 0;
}
'''

    def test_replay_queue_blocks_start_until_playback_drains(self):
        self.compile_and_run(self.build_driver())


if __name__ == "__main__":
    unittest.main()
