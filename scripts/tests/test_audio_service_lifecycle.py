"""Verify AudioService::~AudioService() stops and deletes audio_power_timer_ before event_group_."""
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


class AudioServiceLifecycleTest(unittest.TestCase):
    def test_destructor_stops_and_deletes_power_timer_before_event_group(self):
        cc = (ROOT / 'main/audio/audio_service.cc').read_text(encoding='utf8')
        dtor = block(cc, 'AudioService::~AudioService()')
        code = r"""
#include <cassert>
#include <string>
#include <vector>

struct Timer {};
using esp_timer_handle_t = Timer*;
struct EventGroup {};
using EventGroupHandle_t = EventGroup*;

static std::vector<std::string> g_events;

int esp_timer_stop(esp_timer_handle_t t) {
    assert(t != nullptr);
    g_events.push_back("stop_timer");
    return 0;
}
int esp_timer_delete(esp_timer_handle_t t) {
    assert(t != nullptr);
    g_events.push_back("delete_timer");
    return 0;
}
void vEventGroupDelete(EventGroupHandle_t g) {
    assert(g != nullptr);
    g_events.push_back("delete_event_group");
}
void esp_opus_enc_close(void*) { g_events.push_back("close_enc"); }
void esp_opus_dec_close(void*) { g_events.push_back("close_dec"); }
void esp_ae_rate_cvt_close(void*) { g_events.push_back("close_cvt"); }

struct AudioService {
    esp_timer_handle_t audio_power_timer_ = nullptr;
    EventGroupHandle_t event_group_ = nullptr;
    void* opus_encoder_ = nullptr;
    void* opus_decoder_ = nullptr;
    void* input_resampler_ = nullptr;
    void* output_resampler_ = nullptr;
    ~AudioService();
};

@dtor

int main() {
    Timer timer;
    EventGroup group;
    {
        AudioService svc;
        svc.audio_power_timer_ = &timer;
        svc.event_group_ = &group;
    }
    assert(g_events.size() == 3);
    assert(g_events[0] == "stop_timer");
    assert(g_events[1] == "delete_timer");
    assert(g_events[2] == "delete_event_group");

    // Null handles must be safe to destroy.
    g_events.clear();
    {
        AudioService svc;
    }
    assert(g_events.empty());
    return 0;
}
"""
        code = code.replace('@dtor', dtor)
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
