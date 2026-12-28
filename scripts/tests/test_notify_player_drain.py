"""Verify NotifyPlayer ignores stale OnPlaybackDrained callbacks while audio is still queued."""
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def block(text, marker):
    """Extract one braced C++ block starting at marker."""
    start = text.index(marker)
    depth = 0
    for i in range(text.index('{', start), len(text)):
        if text[i] == '{':
            depth += 1
        elif text[i] == '}':
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise ValueError(f'Unclosed block: {marker}')


class NotifyPlayerDrainTest(unittest.TestCase):
    def test_stale_drain_does_not_complete_before_playback_is_idle(self):
        cc = (ROOT / 'main/notify/notify_player.cc').read_text(encoding='utf8')
        on_drained = block(cc, 'void NotifyPlayer::OnPlaybackDrained()')
        code = r"""
#include <cassert>
#include <cstdint>
#include <functional>
#include <mutex>

#define TAG "NotifyPlayer"
#define ESP_LOGW(...) ((void)0)

struct AudioService {
    bool idle = false;
    bool IsPlaybackIdle() const { return idle; }
};

struct NotifyPlayer {
    using FinishedCallback = std::function<void(uint32_t, bool)>;
    AudioService& audio_service_;
    std::mutex mutex_;
    bool active_ = true;
    bool playback_drained_ = false;
    bool http_finished_ = false;
    bool stream_started_ = true;
    uint32_t playback_id_ = 7;
    uint32_t underrun_count_ = 0;
    uint32_t last_playback_position_ms_ = 120;
    FinishedCallback finished_callback_;

    explicit NotifyPlayer(AudioService& svc) : audio_service_(svc) {}

    FinishedCallback CompleteLocked(uint32_t& out_id) {
        active_ = false;
        out_id = playback_id_;
        return std::move(finished_callback_);
    }

    void OnPlaybackDrained();
};

@on_drained

int main() {
    AudioService audio;
    NotifyPlayer player(audio);
    int finished_calls = 0;
    uint32_t finished_id = 0;
    bool finished_ok = false;
    player.finished_callback_ = [&](uint32_t id, bool ok) {
        ++finished_calls;
        finished_id = id;
        finished_ok = ok;
    };

    // 1. A delayed OnPlaybackDrained from an earlier packet arrives after a new packet
    //    is already queued (audio.idle == false). Must not set playback_drained_ or complete.
    audio.idle = false;
    player.http_finished_ = true;
    player.OnPlaybackDrained();
    assert(player.active_);
    assert(!player.playback_drained_);
    assert(finished_calls == 0);
    assert(player.underrun_count_ == 0);

    // 2. Once playback actually drains (audio.idle == true), completion fires once.
    audio.idle = true;
    player.OnPlaybackDrained();
    assert(!player.active_);
    assert(player.playback_drained_);
    assert(finished_calls == 1 && finished_id == 7 && finished_ok);
    return 0;
}
"""
        code = code.replace('@on_drained', on_drained)
        self.compile_and_run(code)

    def compile_and_run(self, code):
        if not shutil.which('c++') and not importlib.util.find_spec('ziglang'):
            self.skipTest('requires c++ or ziglang')
        compiler = [shutil.which('c++')] if shutil.which('c++') else [sys.executable, '-m', 'ziglang', 'c++']
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory) / 'test.cc'
            exe = src.with_suffix('.exe')
            src.write_text(code, encoding='utf8')
            subprocess.run([*compiler, '-std=c++17', str(src), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
