"""Keep each factory audio-test session's replay free of frames from earlier sessions."""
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


class AudioTestingQueueTest(unittest.TestCase):
    def test_late_frame_does_not_leak_into_next_session(self):
        cc = (ROOT / 'main/audio/audio_service.cc').read_text(encoding='utf8')
        enable = block(cc, 'void AudioService::EnableAudioTesting(bool enable)')
        push = block(cc, '} else if (task.type == kAudioTaskTypeEncodeToTestingQueue) {')
        push = push[push.index('{') + 1:push.rindex('}')]
        code = r"""
#include <cassert>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <functional>
#define ESP_LOGI(...) ((void)0)
#define AS_EVENT_AUDIO_TESTING_RUNNING (1 << 0)
#define AUDIO_TESTING_MIN_DURATION_MS 2000
typedef unsigned EventBits_t;
struct EventGroup { EventBits_t bits = 0; };
typedef EventGroup* EventGroupHandle_t;
int64_t fake_time_us = 0;
int64_t esp_timer_get_time() { return fake_time_us; }
EventBits_t xEventGroupGetBits(EventGroupHandle_t g) { return g->bits; }
void xEventGroupSetBits(EventGroupHandle_t g, EventBits_t b) { g->bits |= b; }
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t b) {
    EventBits_t prev = g->bits;
    g->bits &= ~b;
    return prev;
}
struct AudioStreamPacket { int id; };
template <typename T> struct Queue {
    std::deque<T> items;
    bool push_back(T v) { if (items.size() >= 4) return false; items.push_back(std::move(v)); return true; }
    void clear() { items.clear(); }
    bool empty() const { return items.empty(); }
    void swap(Queue& o) { items.swap(o.items); }
};
struct Cv { void notify_all() {} };
struct Callbacks { std::function<void()> on_audio_testing_queue_full; };
struct AudioService {
    EventGroup group;
    EventGroupHandle_t event_group_ = &group;
    std::mutex audio_queue_mutex_;
    Cv audio_queue_cv_;
    Callbacks callbacks_;
    bool playback_drained_notified_ = true;
    int64_t audio_testing_start_ms_ = 0;
    Queue<std::unique_ptr<AudioStreamPacket>> audio_testing_queue_, audio_decode_queue_;
    void EnableAudioTesting(bool enable);
    void Encoded(int id) {
        auto packet = std::make_unique<AudioStreamPacket>(AudioStreamPacket{id});
        @push
    }
};
@enable
int ids(Queue<std::unique_ptr<AudioStreamPacket>>& q, int index) { return q.items[index]->id; }
int main() {
    AudioService s;
    s.EnableAudioTesting(true);
    s.Encoded(1);
    s.Encoded(2);
    fake_time_us += 3000 * 1000;
    s.EnableAudioTesting(false);
    assert(s.audio_decode_queue_.items.size() == 2 && ids(s.audio_decode_queue_, 0) == 1);
    // A frame that was still being encoded when the session stopped.
    s.Encoded(99);
    assert(s.audio_testing_queue_.empty());
    // Even if a stale frame slipped in by another path, a new session starts clean.
    s.audio_testing_queue_.push_back(std::make_unique<AudioStreamPacket>(AudioStreamPacket{98}));
    s.EnableAudioTesting(true);
    s.Encoded(3);
    fake_time_us += 3000 * 1000;
    s.EnableAudioTesting(false);
    assert(s.audio_decode_queue_.items.size() == 1 && ids(s.audio_decode_queue_, 0) == 3);
    return 0;
}
"""
        code = code.replace('@push', push).replace('@enable', enable)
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
