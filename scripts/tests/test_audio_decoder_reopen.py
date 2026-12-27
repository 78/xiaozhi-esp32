"""Verify SetDecodeSampleRate recovers after a failed reopen, releases output_resampler_, and rejects invalid params."""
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


class AudioDecoderReopenTest(unittest.TestCase):
    def test_recovers_after_failed_open_and_cleans_output_resampler(self):
        cc = (ROOT / 'main/audio/audio_service.cc').read_text(encoding='utf8')
        method = block(cc, 'bool AudioService::SetDecodeSampleRate(int sample_rate, int frame_duration)')
        code = r"""
#include <cassert>
#include <cstddef>
#include <mutex>
#include <thread>

#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_AUDIO_ERR_OK 0
#define ESP_AUDIO_ERR_FAIL -1
#define ESP_AUDIO_MONO 1

struct esp_opus_dec_cfg_t { int sample_rate; int frame_duration; };
#define OPUS_DEC_CFG(sr, fd) esp_opus_dec_cfg_t{(sr), (fd)}
struct esp_ae_rate_cvt_cfg_t { int in_rate; int out_rate; int ch; };
#define RATE_CVT_CFG(in_r, out_r, ch) esp_ae_rate_cvt_cfg_t{(in_r), (out_r), (ch)}

struct AudioCodec { int output_sample_rate() const { return 16000; } };
struct Board {
    AudioCodec codec;
    static Board& GetInstance() { static Board b; return b; }
    AudioCodec* GetAudioCodec() { return &codec; }
};

static bool is_locked_by_caller(std::mutex& m) {
    bool locked = false;
    std::thread t([&] {
        if (m.try_lock()) {
            m.unlock();
            locked = false;
        } else {
            locked = true;
        }
    });
    t.join();
    return locked;
}

static std::mutex* g_decoder_mutex = nullptr;
static int g_open_calls = 0;
static int g_close_calls = 0;
static int g_cvt_open_calls = 0;
static int g_cvt_close_calls = 0;
static int g_dummy_handle = 0;
static int g_dummy_cvt_handle = 0;

int esp_opus_dec_open(const esp_opus_dec_cfg_t* cfg, size_t, void** handle) {
    assert(g_decoder_mutex != nullptr && is_locked_by_caller(*g_decoder_mutex));
    ++g_open_calls;
    if (cfg->sample_rate != 16000 && cfg->sample_rate != 24000) {
        *handle = nullptr;
        return ESP_AUDIO_ERR_FAIL;
    }
    *handle = &g_dummy_handle;
    return ESP_AUDIO_ERR_OK;
}
void esp_opus_dec_close(void*) {
    assert(g_decoder_mutex != nullptr && is_locked_by_caller(*g_decoder_mutex));
    ++g_close_calls;
}
int esp_ae_rate_cvt_open(const esp_ae_rate_cvt_cfg_t*, void** h) {
    assert(g_decoder_mutex != nullptr && !is_locked_by_caller(*g_decoder_mutex));
    ++g_cvt_open_calls;
    *h = &g_dummy_cvt_handle;
    return 0;
}
void esp_ae_rate_cvt_close(void*) {
    assert(g_decoder_mutex != nullptr && !is_locked_by_caller(*g_decoder_mutex));
    ++g_cvt_close_calls;
}

struct AudioService {
    std::mutex decoder_mutex_;
    void* opus_decoder_ = nullptr;
    void* output_resampler_ = nullptr;
    int decoder_sample_rate_ = 0;
    int decoder_duration_ms_ = 0;
    int decoder_frame_size_ = 0;
    bool SetDecodeSampleRate(int sample_rate, int frame_duration);
};

@method

int main() {
    AudioService s;
    g_decoder_mutex = &s.decoder_mutex_;

    // 1. Initial valid open at native rate (16000) needs no resampler.
    assert(s.SetDecodeSampleRate(16000, 60));
    assert(s.opus_decoder_ != nullptr && s.output_resampler_ == nullptr);
    assert(s.decoder_sample_rate_ == 16000 && s.decoder_duration_ms_ == 60);
    assert(g_open_calls == 1 && g_close_calls == 0);
    assert(g_cvt_open_calls == 0 && g_cvt_close_calls == 0);
    assert(!is_locked_by_caller(s.decoder_mutex_));

    // 2. Steady-state same parameters short-circuit without reopening.
    assert(s.SetDecodeSampleRate(16000, 60));
    assert(g_open_calls == 1 && g_close_calls == 0);

    // 3. Invalid non-positive params return false without disturbing active decoder.
    assert(!s.SetDecodeSampleRate(0, 60));
    assert(!s.SetDecodeSampleRate(-16000, 60));
    assert(!s.SetDecodeSampleRate(16000, 0));
    assert(!s.SetDecodeSampleRate(16000, -60));
    assert(s.opus_decoder_ != nullptr && s.decoder_sample_rate_ == 16000);
    assert(g_open_calls == 1 && g_close_calls == 0);

    // 4. Switching to mismatched rate (24000) opens output_resampler_.
    assert(s.SetDecodeSampleRate(24000, 60));
    assert(s.opus_decoder_ != nullptr && s.output_resampler_ != nullptr);
    assert(g_open_calls == 2 && g_close_calls == 1);
    assert(g_cvt_open_calls == 1 && g_cvt_close_calls == 0);

    // 5. Switching back to native rate (16000) closes and nulls output_resampler_.
    assert(s.SetDecodeSampleRate(16000, 60));
    assert(s.opus_decoder_ != nullptr && s.output_resampler_ == nullptr);
    assert(g_open_calls == 3 && g_close_calls == 2);
    assert(g_cvt_open_calls == 1 && g_cvt_close_calls == 1);

    // 6. Open resampler at 24000 again, then fail reopen with 99999 -> both cleared.
    assert(s.SetDecodeSampleRate(24000, 60));
    assert(s.output_resampler_ != nullptr && g_cvt_open_calls == 2);
    assert(!s.SetDecodeSampleRate(99999, 60));
    assert(s.opus_decoder_ == nullptr && s.output_resampler_ == nullptr);
    assert(s.decoder_sample_rate_ == 0 && s.decoder_duration_ms_ == 0 && s.decoder_frame_size_ == 0);
    assert(g_cvt_close_calls == 2);
    assert(!is_locked_by_caller(s.decoder_mutex_));

    // 7. Subsequent valid packet recovers cleanly.
    assert(s.SetDecodeSampleRate(16000, 60));
    assert(s.opus_decoder_ != nullptr && s.output_resampler_ == nullptr);
    assert(s.decoder_frame_size_ == 960);
    return 0;
}
"""
        code = code.replace('@method', method)
        self.compile_and_run(code)

    def compile_and_run(self, code):
        if not shutil.which('c++') and not importlib.util.find_spec('ziglang'):
            self.skipTest('requires c++ or ziglang')
        compiler = [shutil.which('c++')] if shutil.which('c++') else [sys.executable, '-m', 'ziglang', 'c++']
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory) / 'test.cc'
            exe = src.with_suffix('.exe')
            src.write_text(code, encoding='utf8')
            subprocess.run([*compiler, '-std=c++17', '-pthread', str(src), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
