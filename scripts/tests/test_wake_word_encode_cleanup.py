"""Verify wake-word encode tasks release RAII buffers before calling vTaskDelete."""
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


class WakeWordEncodeCleanupTest(unittest.TestCase):
    def test_encode_tasks_free_large_buffers_before_vtaskdelete(self):
        afe_cc = (ROOT / 'main/audio/engines/afe_audio_engine.cc').read_text(encoding='utf8')
        xz_cc = (ROOT / 'main/audio/wake_words/xiaozhi_wake.cc').read_text(encoding='utf8')
        mn_cc = (ROOT / 'main/audio/wake_words/esp_multinet.cc').read_text(encoding='utf8')
        afe_method = block(afe_cc, 'void AfeAudioEngine::EncodeWakeWordData()')
        afe_get_method = block(afe_cc, 'bool AfeAudioEngine::GetWakeWordOpus(std::vector<uint8_t>& opus)')
        xz_method = block(xz_cc, 'void XiaozhiWake::EncodeWakeWordData()')
        mn_method = block(mn_cc, 'void EspMultiNet::EncodeWakeWordData()')

        code = r"""
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <new>
#include <vector>

#ifndef CONFIG_SEND_WAKE_WORD_DATA
#define CONFIG_SEND_WAKE_WORD_DATA 1
#endif
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define ESP_AUDIO_ERR_OK 0
#define TAG "Test"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define AS_OPUS_ENC_CONFIG() {}

// Track allocations matching the exact encode input buffer size (960 * int16_t = 1920 B)
// so STL deque chunk allocations inside wake_word_opus_ never cause false positives.
static constexpr size_t kInputSamples = 960;
static constexpr size_t kInputBufBytes = kInputSamples * sizeof(int16_t);
static constexpr size_t kMaxTracked = 64;
static void* g_input_ptrs[kMaxTracked] = {};
static size_t g_live_input_allocs = 0;

void* operator new(std::size_t n) {
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    if (n == kInputBufBytes) {
        for (size_t i = 0; i < kMaxTracked; ++i) {
            if (g_input_ptrs[i] == nullptr) {
                g_input_ptrs[i] = p;
                ++g_live_input_allocs;
                break;
            }
        }
    }
    return p;
}

void operator delete(void* p) noexcept {
    if (p) {
        for (size_t i = 0; i < kMaxTracked; ++i) {
            if (g_input_ptrs[i] == p) {
                g_input_ptrs[i] = nullptr;
                --g_live_input_allocs;
                break;
            }
        }
        std::free(p);
    }
}

void operator delete(void* p, std::size_t) noexcept {
    ::operator delete(p);
}

using StackType_t = uint8_t;
struct StaticTask_t {};
using TaskHandle_t = void*;
struct esp_opus_enc_config_t {};
struct esp_audio_enc_in_frame_t {
    uint8_t* buffer = nullptr;
    int len = 0;
};
struct esp_audio_enc_out_frame_t {
    uint8_t* buffer = nullptr;
    int len = 0;
    int encoded_bytes = 0;
};

static bool g_fail_open = false;
static bool g_fail_heap_alloc = false;
static bool g_fail_task_create = false;
static int g_open_count = 0;
static int g_close_count = 0;
static int g_task_deletes = 0;
static int g_task_creates = 0;
static size_t g_max_live_during_encode = 0;

struct XiaozhiWake;
static XiaozhiWake* g_active_xz_wake = nullptr;
static std::mutex* g_active_mutex = nullptr;

int64_t esp_timer_get_time() { return 1000; }
void* heap_caps_malloc(size_t n, int) {
    if (g_fail_heap_alloc) return nullptr;
    return std::malloc(n ? n : 1);
}
void heap_caps_free(void* p) { std::free(p); }

int esp_opus_enc_open(esp_opus_enc_config_t*, size_t, void** handle) {
    ++g_open_count;
    if (g_fail_open) {
        *handle = nullptr;
        return -1;
    }
    static int dummy = 0;
    *handle = &dummy;
    return 0;
}

void esp_opus_enc_get_frame_size(void*, int* frame_size, int* outbuf_size) {
    *frame_size = static_cast<int>(kInputBufBytes);  // 1920 bytes
    *outbuf_size = 128;
}

int esp_opus_enc_process(void*, esp_audio_enc_in_frame_t*, esp_audio_enc_out_frame_t* out) {
    if (g_live_input_allocs > g_max_live_during_encode) {
        g_max_live_during_encode = g_live_input_allocs;
    }
    out->buffer[0] = 0x42;
    out->encoded_bytes = 1;
    return ESP_AUDIO_ERR_OK;
}

void esp_opus_enc_close(void*) { ++g_close_count; }

struct FakeCache {
    size_t samples = 1920;
    bool cleared = false;
    size_t Size() const { return samples; }
    size_t Read(size_t, int16_t* dst, size_t count) const {
        for (size_t i = 0; i < count; ++i) dst[i] = 0;
        return count;
    }
    void Clear() { cleared = true; samples = 0; }
};

TaskHandle_t xTaskCreateStatic(void (*fn)(void*), const char*, size_t, void* arg, int,
                               StackType_t*, StaticTask_t*) {
    ++g_task_creates;
    if (g_fail_task_create) {
        return nullptr;
    }
    fn(arg);
    return reinterpret_cast<TaskHandle_t>(1);
}

enum class WakeDetector { kXiaozhiWake, kEspMultiNet, kEspWakeNet };

struct XiaozhiWake {
    FakeCache wake_word_audio_cache_;
    std::deque<std::vector<uint8_t>> wake_word_opus_;
    std::mutex wake_word_mutex_;
    std::condition_variable wake_word_cv_;
    bool wake_word_encoding_ = false;
    bool wake_word_encode_task_running_ = false;
    TaskHandle_t wake_word_encode_task_ = nullptr;
    StaticTask_t* wake_word_encode_task_buffer_ = nullptr;
    StackType_t* wake_word_encode_task_stack_ = nullptr;

    void EncodeWakeWordData();
    bool GetWakeWordOpus(std::vector<uint8_t>&) { return false; }
    ~XiaozhiWake() {
        if (wake_word_encode_task_stack_) heap_caps_free(wake_word_encode_task_stack_);
        if (wake_word_encode_task_buffer_) heap_caps_free(wake_word_encode_task_buffer_);
    }
};

struct AfeAudioEngine {
    WakeDetector wake_detector_ = WakeDetector::kEspWakeNet;
    XiaozhiWake* xiaozhi_wake_ = nullptr;
    XiaozhiWake* esp_multinet_ = nullptr;
    FakeCache wake_word_audio_cache_;
    std::deque<std::vector<uint8_t>> wake_word_opus_;
    std::mutex wake_word_mutex_;
    std::condition_variable wake_word_cv_;
    bool wake_word_encoding_ = false;
    bool wake_word_encode_task_running_ = false;
    TaskHandle_t wake_word_encode_task_ = nullptr;
    StaticTask_t* wake_word_encode_task_buffer_ = nullptr;
    StackType_t* wake_word_encode_task_stack_ = nullptr;

    void EncodeWakeWordData();
    bool GetWakeWordOpus(std::vector<uint8_t>& opus);
    ~AfeAudioEngine() {
        if (wake_word_encode_task_stack_) heap_caps_free(wake_word_encode_task_stack_);
        if (wake_word_encode_task_buffer_) heap_caps_free(wake_word_encode_task_buffer_);
    }
};

struct EspMultiNet {
    FakeCache wake_word_audio_cache_;
    std::deque<std::vector<uint8_t>> wake_word_opus_;
    std::mutex wake_word_mutex_;
    std::condition_variable wake_word_cv_;
    TaskHandle_t wake_word_encode_task_ = nullptr;
    StaticTask_t* wake_word_encode_task_buffer_ = nullptr;
    StackType_t* wake_word_encode_task_stack_ = nullptr;

    void EncodeWakeWordData();
    ~EspMultiNet() {
        if (wake_word_encode_task_stack_) heap_caps_free(wake_word_encode_task_stack_);
        if (wake_word_encode_task_buffer_) heap_caps_free(wake_word_encode_task_buffer_);
    }
};

void vTaskDelete(void*) {
    ++g_task_deletes;
    assert(g_live_input_allocs == 0);
    if (g_active_mutex != nullptr) {
        assert(g_active_mutex->try_lock());
        g_active_mutex->unlock();
    }
    if (g_active_xz_wake != nullptr) {
        assert(!g_active_xz_wake->wake_word_encode_task_running_);
    }
}

@afe_method

@afe_get_method

@xz_method

@mn_method

static void reset_counters() {
    g_fail_open = false;
    g_fail_heap_alloc = false;
    g_fail_task_create = false;
    g_open_count = 0;
    g_close_count = 0;
    g_task_deletes = 0;
    g_task_creates = 0;
    g_max_live_during_encode = 0;
    g_active_xz_wake = nullptr;
    g_active_mutex = nullptr;
    assert(g_live_input_allocs == 0);
}

int main() {
#if CONFIG_SEND_WAKE_WORD_DATA
    // 1. AfeAudioEngine normal encode path + drain via GetWakeWordOpus
    reset_counters();
    {
        AfeAudioEngine engine;
        std::vector<uint8_t> opus;
        // Idle GetWakeWordOpus must return false without blocking
        assert(!engine.GetWakeWordOpus(opus));
        engine.EncodeWakeWordData();
        assert(g_open_count == 1 && g_close_count == 1 && g_task_deletes == 1);
        assert(g_max_live_during_encode == 1);
        assert(engine.wake_word_audio_cache_.cleared);
        assert(!engine.wake_word_encode_task_running_);
        assert(engine.GetWakeWordOpus(opus) && opus.size() == 1 && opus[0] == 0x42);
        assert(engine.GetWakeWordOpus(opus) && opus.size() == 1 && opus[0] == 0x42);
        assert(!engine.GetWakeWordOpus(opus));
        assert(!engine.wake_word_encoding_);
    }

    // 2. AfeAudioEngine encoder-open failure path
    reset_counters();
    g_fail_open = true;
    {
        AfeAudioEngine engine;
        engine.EncodeWakeWordData();
        assert(g_open_count == 1 && g_close_count == 0 && g_task_deletes == 1);
        assert(engine.wake_word_audio_cache_.cleared);
        assert(!engine.wake_word_encode_task_running_);
        std::vector<uint8_t> opus;
        assert(!engine.GetWakeWordOpus(opus));
    }

    // 2b. AfeAudioEngine empty cache fast path (no alloc, no task)
    reset_counters();
    {
        AfeAudioEngine engine;
        engine.wake_word_audio_cache_.samples = 0;
        engine.EncodeWakeWordData();
        assert(g_task_creates == 0);
        assert(engine.wake_word_encode_task_stack_ == nullptr);
        assert(engine.wake_word_encode_task_buffer_ == nullptr);
        std::vector<uint8_t> opus;
        assert(!engine.GetWakeWordOpus(opus));
        assert(!engine.wake_word_encoding_);
    }

    // 2c. AfeAudioEngine stack/TCB OOM graceful fallback (no assert abort)
    reset_counters();
    g_fail_heap_alloc = true;
    {
        AfeAudioEngine engine;
        engine.EncodeWakeWordData();
        assert(g_task_creates == 0);
        assert(engine.wake_word_audio_cache_.cleared);
        assert(!engine.wake_word_encode_task_running_);
        std::vector<uint8_t> opus;
        assert(!engine.GetWakeWordOpus(opus));
        assert(!engine.wake_word_encoding_);
    }

    // 2d. AfeAudioEngine xTaskCreateStatic failure fallback
    reset_counters();
    g_fail_task_create = true;
    {
        AfeAudioEngine engine;
        engine.EncodeWakeWordData();
        assert(g_task_creates == 1 && g_task_deletes == 0);
        assert(engine.wake_word_audio_cache_.cleared);
        assert(!engine.wake_word_encode_task_running_);
        std::vector<uint8_t> opus;
        assert(!engine.GetWakeWordOpus(opus));
        assert(!engine.wake_word_encoding_);
    }

    // 3. XiaozhiWake normal encode path
    reset_counters();
    {
        XiaozhiWake xz;
        g_active_xz_wake = &xz;
        xz.EncodeWakeWordData();
        assert(g_open_count == 1 && g_close_count == 1 && g_task_deletes == 1);
        assert(g_max_live_during_encode == 1);
        assert(xz.wake_word_audio_cache_.cleared);
        assert(!xz.wake_word_encode_task_running_);
        assert(xz.wake_word_opus_.size() == 3);
        assert(xz.wake_word_opus_.back().empty());
    }

    // 4. XiaozhiWake encoder-open failure path
    reset_counters();
    g_fail_open = true;
    {
        XiaozhiWake xz;
        g_active_xz_wake = &xz;
        g_active_mutex = &xz.wake_word_mutex_;
        xz.EncodeWakeWordData();
        assert(g_open_count == 1 && g_close_count == 0 && g_task_deletes == 1);
        assert(xz.wake_word_audio_cache_.cleared);
        assert(!xz.wake_word_encode_task_running_);
        assert(xz.wake_word_opus_.size() == 1);
        assert(xz.wake_word_opus_.back().empty());
    }

    // 5. EspMultiNet normal encode path
    reset_counters();
    {
        EspMultiNet mn;
        g_active_mutex = &mn.wake_word_mutex_;
        mn.EncodeWakeWordData();
        assert(g_open_count == 1 && g_close_count == 1 && g_task_deletes == 1);
        assert(g_max_live_during_encode == 1);
        assert(mn.wake_word_audio_cache_.cleared);
        assert(mn.wake_word_opus_.size() == 3);
        assert(mn.wake_word_opus_.back().empty());
    }

    // 6. EspMultiNet encoder-open failure path (must unlock wake_word_mutex_ before vTaskDelete)
    reset_counters();
    g_fail_open = true;
    {
        EspMultiNet mn;
        g_active_mutex = &mn.wake_word_mutex_;
        mn.EncodeWakeWordData();
        assert(g_open_count == 1 && g_close_count == 0 && g_task_deletes == 1);
        assert(mn.wake_word_audio_cache_.cleared);
        assert(mn.wake_word_opus_.size() == 1);
        assert(mn.wake_word_opus_.back().empty());
    }
#else
    // CONFIG_SEND_WAKE_WORD_DATA=0 must be a clean no-op with zero task/alloc
    reset_counters();
    {
        AfeAudioEngine engine;
        std::vector<uint8_t> opus;
        engine.EncodeWakeWordData();
        assert(g_task_creates == 0);
        assert(!engine.GetWakeWordOpus(opus));
    }
#endif

    return 0;
}
"""
        code = (code.replace('@afe_method', afe_method)
                    .replace('@afe_get_method', afe_get_method)
                    .replace('@xz_method', xz_method)
                    .replace('@mn_method', mn_method))
        self.compile_and_run(code, ['-DCONFIG_SEND_WAKE_WORD_DATA=1'])
        self.compile_and_run(code, ['-DCONFIG_SEND_WAKE_WORD_DATA=0'])

    def compile_and_run(self, code, extra_flags=None):
        if not shutil.which('c++') and not importlib.util.find_spec('ziglang'):
            self.skipTest('requires c++ or ziglang')
        compiler = ([shutil.which('c++')]
                    if shutil.which('c++')
                    else [sys.executable, '-m', 'ziglang', 'c++'])
        flags = list(extra_flags or [])
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory) / 'test.cc'
            exe = src.with_suffix('.exe')
            src.write_text(code, encoding='utf8')
            subprocess.run([*compiler, '-std=c++17', '-UNDEBUG', *flags, str(src), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
