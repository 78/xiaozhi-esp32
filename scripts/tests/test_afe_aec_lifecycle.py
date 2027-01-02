"""Verify AfeAudioEngine XiaozhiAEC reset race, task-init cleanup, shutdown sync,
UpdateActiveState() serialization, partial-init rollback, and wake-word encode synchronization."""

import importlib.util
import os
from pathlib import Path
import shlex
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
    for i in range(text.index("{", start), len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start : i + 1]
    raise ValueError(f"Unclosed block: {marker}")


def find_cpp_compiler():
    env_cxx = os.environ.get("CXX")
    if env_cxx:
        parts = shlex.split(env_cxx)
        if parts and shutil.which(parts[0]):
            return parts
    if shutil.which("c++"):
        return [shutil.which("c++")]
    if importlib.util.find_spec("ziglang"):
        return [sys.executable, "-m", "ziglang", "c++"]
    return None


class AfeAecLifecycleTest(unittest.TestCase):
    def compile_and_run(self, code: str, extra_flags=None):
        cxx = find_cpp_compiler()
        if not cxx:
            self.skipTest("requires a host C++17 compiler or ziglang")
        flags = list(extra_flags or [])
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory) / "test.cc"
            exe = src.with_suffix(".exe")
            src.write_text(code, encoding="utf-8")
            c_res = subprocess.run(
                [*cxx, "-std=c++17", "-O2", "-UNDEBUG", "-pthread", *flags, str(src), "-o", str(exe)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(c_res.returncode, 0, c_res.stderr)
            r_res = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
            self.assertEqual(r_res.returncode, 0, r_res.stderr)

    def run_for_source(self, afe_cc_path: Path, extra_flags=None):
        src_text = afe_cc_path.read_text(encoding="utf-8")
        aec_task_fn = block(src_text, "void AfeAudioEngine::AecTask()")
        reset_fn = block(src_text, "void AfeAudioEngine::ApplyPendingReset()")
        dtor_fn = block(src_text, "AfeAudioEngine::~AfeAudioEngine()")

        # Verify Initialize() creates aec_task_ before processing_task_ and cleans up afe_data_ on failure
        init_fn = block(src_text, "bool AfeAudioEngine::Initialize(")
        aec_pos = init_fn.index("aec_task_ = xTaskCreateStaticPinnedToCore(")
        proc_pos = init_fn.index("processing_task_ = xTaskCreateStatic(")
        self.assertLess(aec_pos, proc_pos, "aec_task_ must be created before processing_task_")
        aec_fail_block = init_fn[aec_pos:proc_pos]
        self.assertIn(
            "afe_iface_->destroy(afe_data_)",
            aec_fail_block,
            "aec_task_ creation failure must destroy afe_data_",
        )

        # Verify UpdateActiveState() holds input_buffer_mutex_ when calling aec_cv_.notify_one()
        upd_fn = block(src_text, "void AfeAudioEngine::UpdateActiveState()")
        self.assertIn(
            "std::lock_guard<std::mutex> lock(input_buffer_mutex_);\n        aec_cv_.notify_one();",
            upd_fn,
            "UpdateActiveState() must hold input_buffer_mutex_ around aec_cv_.notify_one()",
        )

        harness = r"""
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define TAG "Test"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)

using EventBits_t = uint32_t;
using EventGroupHandle_t = void*;
using TaskHandle_t = void*;
using StaticTask_t = int;
using StackType_t = uint8_t;
struct xz_aec_t {};
struct esp_afe_sr_data_t {};
struct AudioCodec { int input_channels() const { return 2; } };
struct EspMultiNet {};
struct XiaozhiWake {};
struct srmodel_list_t {};

static constexpr EventBits_t kAfeActive = 1 << 2;
static constexpr EventBits_t kWakeWordEnabled = 1 << 0;
static constexpr EventBits_t kVoiceProcessingEnabled = 1 << 1;

static std::atomic<EventBits_t> g_bits{kAfeActive | kWakeWordEnabled};
static std::atomic<int> g_feed_calls{0};
static std::atomic<int> g_reset_calls{0};
static std::atomic<int> g_destroy_calls{0};
static std::atomic<int> g_afe_reset_calls{0};
static std::function<void()> g_on_process;

static EventBits_t xEventGroupGetBits(EventGroupHandle_t) { return g_bits.load(); }
static void vEventGroupDelete(EventGroupHandle_t) {}
static void vTaskDelay(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void heap_caps_free(void* p) { std::free(p); }
static void esp_srmodel_deinit(srmodel_list_t*) {}

static int xz_aec_get_chunksize(const xz_aec_t*) { return 4; }
static void xz_aec_reset(xz_aec_t*) { ++g_reset_calls; }
static void xz_aec_destroy(xz_aec_t*) { ++g_destroy_calls; }
static int xz_aec_process(xz_aec_t*, const int16_t* mic, const int16_t*, int16_t* out) {
    if (g_on_process) {
        g_on_process();
    }
    std::memcpy(out, mic, 4 * sizeof(int16_t));
    return 4;
}

struct esp_afe_sr_iface_t {
    int (*get_feed_chunksize)(esp_afe_sr_data_t*);
    int (*feed)(esp_afe_sr_data_t*, int16_t*);
    void (*reset_buffer)(esp_afe_sr_data_t*);
    void (*destroy)(esp_afe_sr_data_t*);
};

static int fake_chunksize(esp_afe_sr_data_t*) { return 4; }
static int fake_feed(esp_afe_sr_data_t*, int16_t*) {
    ++g_feed_calls;
    return 4;
}
static void fake_reset_buf(esp_afe_sr_data_t*) { ++g_afe_reset_calls; }
static void fake_destroy(esp_afe_sr_data_t*) {}
static esp_afe_sr_iface_t g_iface = {fake_chunksize, fake_feed, fake_reset_buf, fake_destroy};

struct AfeAudioEngine {
    AudioCodec* codec_ = nullptr;
    srmodel_list_t* models_ = nullptr;
    bool owns_models_ = false;
    const esp_afe_sr_iface_t* afe_iface_ = &g_iface;
    esp_afe_sr_data_t* afe_data_ = nullptr;
    EventGroupHandle_t event_group_ = nullptr;
    TaskHandle_t processing_task_ = nullptr;
    StaticTask_t* processing_task_buffer_ = nullptr;
    StackType_t* processing_task_stack_ = nullptr;
    std::atomic<bool> device_aec_enabled_{false};
    std::atomic<bool> reset_pending_{false};
    std::unique_ptr<EspMultiNet> esp_multinet_;
    std::unique_ptr<XiaozhiWake> xiaozhi_wake_;
    std::vector<int16_t> input_buffer_;
    std::mutex state_mutex_;
    std::mutex input_buffer_mutex_;
    xz_aec_t* xz_aec_ = nullptr;
    TaskHandle_t aec_task_ = nullptr;
    StaticTask_t* aec_task_buffer_ = nullptr;
    StackType_t* aec_task_stack_ = nullptr;
    std::condition_variable aec_cv_;
    std::mutex afe_feed_mutex_;
    std::atomic<bool> aec_reset_pending_{false};
    std::atomic<bool> aec_stop_{false};
    std::atomic<bool> aec_task_exited_{false};
    TaskHandle_t wake_word_encode_task_ = nullptr;
    StaticTask_t* wake_word_encode_task_buffer_ = nullptr;
    StackType_t* wake_word_encode_task_stack_ = nullptr;
    std::deque<std::vector<uint8_t>> wake_word_opus_;
    std::mutex wake_word_mutex_;
    std::condition_variable wake_word_cv_;
    bool wake_word_encoding_ = false;
    bool wake_word_encode_task_running_ = false;

    ~AfeAudioEngine();
    void ApplyPendingReset();
    void AecTask();
};

@DTOR@
@RESET@
@AEC_TASK@

int main() {
    // 1. Mid-process reset must discard pre-reset stale audio instead of calling afe_iface_->feed()
    {
        g_feed_calls = 0;
        g_reset_calls = 0;
        g_afe_reset_calls = 0;
        g_bits = kAfeActive | kWakeWordEnabled;
        AudioCodec codec;
        esp_afe_sr_data_t afe_data;
        xz_aec_t aec;
        AfeAudioEngine engine;
        engine.codec_ = &codec;
        engine.afe_data_ = &afe_data;
        engine.xz_aec_ = &aec;
        engine.aec_task_ = reinterpret_cast<TaskHandle_t>(1);
        engine.input_buffer_.assign(8, 42);

        g_on_process = [&engine]() {
            engine.reset_pending_.store(true);
            engine.ApplyPendingReset();
            // Stop after this single iteration
            engine.aec_stop_.store(true);
        };
        std::thread worker([&engine]() {
            engine.AecTask();
            engine.aec_task_exited_.store(true);
        });
        worker.join();
        assert(g_afe_reset_calls == 1);
        assert(g_feed_calls == 0);  // Pre-reset frame MUST be discarded!
        engine.afe_data_ = nullptr;
        engine.xz_aec_ = nullptr;
        engine.aec_task_ = nullptr;
    }

    // 2. Repeated shutdown under mutex completes cleanly without lost wakeup
    for (int iter = 0; iter < 50; ++iter) {
        g_on_process = nullptr;
        g_bits = kAfeActive | kWakeWordEnabled;
        AudioCodec codec;
        esp_afe_sr_data_t afe_data;
        xz_aec_t aec;
        AfeAudioEngine* engine = new AfeAudioEngine();
        engine->codec_ = &codec;
        engine->afe_data_ = &afe_data;
        engine->xz_aec_ = &aec;
        engine->aec_task_ = reinterpret_cast<TaskHandle_t>(1);
        engine->aec_stop_.store(false);
        engine->aec_task_exited_.store(false);
        std::thread worker([engine]() {
            engine->AecTask();
            engine->aec_task_exited_.store(true);
        });
        delete engine;
        worker.join();
    }
    return 0;
}
"""
        code = (
            harness.replace("@DTOR@", dtor_fn)
            .replace("@RESET@", reset_fn)
            .replace("@AEC_TASK@", aec_task_fn)
        )
        self.compile_and_run(code, extra_flags)

    def run_update_state_race_test(self, afe_cc_path: Path, extra_flags=None):
        src_text = afe_cc_path.read_text(encoding="utf-8")
        upd_fn = block(src_text, "void AfeAudioEngine::UpdateActiveState()")
        harness = r"""
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

using EventBits_t = uint32_t;
using EventGroupHandle_t = void*;
struct esp_afe_sr_data_t {};

static constexpr EventBits_t kWakeWordEnabled = 1 << 0;
static constexpr EventBits_t kVoiceProcessingEnabled = 1 << 1;
static constexpr EventBits_t kAfeActive = 1 << 2;
static constexpr bool kUseAfeForVoiceProcessing = true;

static std::atomic<EventBits_t> g_bits{0};
static std::mutex g_sync_mu;
static std::condition_variable g_sync_cv;
static bool g_t1_read = false;
static bool g_t2_done = false;
static thread_local bool t_is_t1 = false;
static bool g_hook_fired = false;

static EventBits_t xEventGroupGetBits(EventGroupHandle_t) {
    EventBits_t val = g_bits.load();
    if (t_is_t1 && !g_hook_fired) {
        g_hook_fired = true;
        {
            std::lock_guard<std::mutex> lk(g_sync_mu);
            g_t1_read = true;
        }
        g_sync_cv.notify_all();
        std::unique_lock<std::mutex> lk(g_sync_mu);
        g_sync_cv.wait_for(lk, std::chrono::milliseconds(60), []() { return g_t2_done; });
    }
    return val;
}
static void xEventGroupSetBits(EventGroupHandle_t, EventBits_t b) { g_bits.fetch_or(b); }
static void xEventGroupClearBits(EventGroupHandle_t, EventBits_t b) { g_bits.fetch_and(~b); }

struct AfeAudioEngine {
    EventGroupHandle_t event_group_ = reinterpret_cast<EventGroupHandle_t>(1);
    esp_afe_sr_data_t* afe_data_ = nullptr;
    std::atomic<uint32_t> control_generation_{0};
    std::atomic<bool> reset_pending_{false};
    std::atomic<bool> output_reset_pending_{false};
    std::atomic<bool> afe_control_dirty_{false};
    std::vector<int16_t> input_buffer_;
    std::mutex state_mutex_;
    std::mutex input_buffer_mutex_;
    std::condition_variable aec_cv_;

    void UpdateActiveState();
};

@UPD@

int main() {
    esp_afe_sr_data_t afe_data;
    AfeAudioEngine engine;
    engine.afe_data_ = &afe_data;
    g_bits.store(0);

    std::thread t1([&]() {
        t_is_t1 = true;
        engine.UpdateActiveState();
    });
    std::thread t2([&]() {
        {
            std::unique_lock<std::mutex> lk(g_sync_mu);
            g_sync_cv.wait(lk, []() { return g_t1_read; });
        }
        g_bits.fetch_or(kVoiceProcessingEnabled);
        engine.UpdateActiveState();
        {
            std::lock_guard<std::mutex> lk(g_sync_mu);
            g_t2_done = true;
        }
        g_sync_cv.notify_all();
    });
    t1.join();
    t2.join();

    // Voice processing is enabled, so kAfeActive MUST remain set.
    assert((g_bits.load() & kVoiceProcessingEnabled) != 0);
    assert((g_bits.load() & kAfeActive) != 0);
    return 0;
}
"""
        code = harness.replace("@UPD@", upd_fn)
        self.compile_and_run(code, extra_flags)

    def run_encode_overlap_and_dtor_test(self, afe_cc_path: Path, extra_flags=None):
        src_text = afe_cc_path.read_text(encoding="utf-8")
        enc_fn = block(src_text, "void AfeAudioEngine::EncodeWakeWordData()")
        dtor_fn = block(src_text, "AfeAudioEngine::~AfeAudioEngine()")
        harness = r"""
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#define CONFIG_SEND_WAKE_WORD_DATA 1
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define ESP_AUDIO_ERR_OK 0
#define TAG "Test"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define AS_OPUS_ENC_CONFIG() {}
#define pdMS_TO_TICKS(x) (x)

using StackType_t = uint8_t;
struct StaticTask_t {};
using TaskHandle_t = void*;
using EventGroupHandle_t = void*;
struct xz_aec_t {};
struct esp_afe_sr_data_t {};
struct esp_afe_sr_iface_t { void (*destroy)(esp_afe_sr_data_t*); };
struct srmodel_list_t {};
struct EspMultiNet { void EncodeWakeWordData() {} };
struct XiaozhiWake { void EncodeWakeWordData() {} };
struct esp_opus_enc_config_t {};
struct esp_audio_enc_in_frame_t { uint8_t* buffer = nullptr; int len = 0; };
struct esp_audio_enc_out_frame_t { uint8_t* buffer = nullptr; int len = 0; int encoded_bytes = 0; };

enum class WakeDetector { kNone, kEspWakeNet, kEspMultiNet, kXiaozhiWake };

static std::atomic<int> g_live_tasks{0};
static std::atomic<int> g_peak_tasks{0};
static std::atomic<bool> g_task_in_progress{false};
static std::atomic<bool> g_stack_freed_while_running{false};
static std::vector<std::thread> g_threads;
static std::mutex g_threads_mu;

int64_t esp_timer_get_time() { return 1000; }
void* heap_caps_malloc(size_t n, int) { return std::malloc(n ? n : 1); }
void heap_caps_free(void* p) {
    if (g_task_in_progress.load()) {
        g_stack_freed_while_running.store(true);
    }
    std::free(p);
}
void vTaskDelay(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void vEventGroupDelete(EventGroupHandle_t) {}
void esp_srmodel_deinit(srmodel_list_t*) {}
void xz_aec_destroy(xz_aec_t*) {}
void vTaskDelete(void*) {}

int esp_opus_enc_open(esp_opus_enc_config_t*, size_t, void** handle) {
    static int dummy = 0;
    *handle = &dummy;
    return 0;
}
void esp_opus_enc_get_frame_size(void*, int* frame_size, int* outbuf_size) {
    *frame_size = 16 * sizeof(int16_t);
    *outbuf_size = 32;
}
int esp_opus_enc_process(void*, esp_audio_enc_in_frame_t*, esp_audio_enc_out_frame_t* out) {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    out->buffer[0] = 0x5A;
    out->encoded_bytes = 1;
    return ESP_AUDIO_ERR_OK;
}
void esp_opus_enc_close(void*) {}

struct FakeCache {
    std::atomic<size_t> samples{32};
    size_t Size() const { return samples.load(); }
    size_t Read(size_t, int16_t* dst, size_t count) const {
        for (size_t i = 0; i < count; ++i) dst[i] = 0;
        return count;
    }
    void Clear() { samples.store(0); }
};

TaskHandle_t xTaskCreateStatic(void (*fn)(void*), const char*, size_t, void* arg, int,
                               StackType_t*, StaticTask_t*) {
    std::lock_guard<std::mutex> lk(g_threads_mu);
    g_threads.emplace_back([fn, arg]() {
        int cur = ++g_live_tasks;
        int prev = g_peak_tasks.load();
        while (cur > prev && !g_peak_tasks.compare_exchange_weak(prev, cur)) {}
        g_task_in_progress.store(true);
        fn(arg);
        g_task_in_progress.store(false);
        --g_live_tasks;
    });
    return reinterpret_cast<TaskHandle_t>(1);
}

struct AfeAudioEngine {
    WakeDetector wake_detector_ = WakeDetector::kEspWakeNet;
    std::unique_ptr<XiaozhiWake> xiaozhi_wake_;
    std::unique_ptr<EspMultiNet> esp_multinet_;
    FakeCache wake_word_audio_cache_;
    std::deque<std::vector<uint8_t>> wake_word_opus_;
    std::mutex wake_word_mutex_;
    std::condition_variable wake_word_cv_;
    bool wake_word_encoding_ = false;
    bool wake_word_encode_task_running_ = false;
    TaskHandle_t wake_word_encode_task_ = nullptr;
    StaticTask_t* wake_word_encode_task_buffer_ = nullptr;
    StackType_t* wake_word_encode_task_stack_ = nullptr;
    TaskHandle_t aec_task_ = nullptr;
    std::mutex input_buffer_mutex_;
    std::atomic<bool> aec_stop_{false};
    std::atomic<bool> aec_task_exited_{false};
    std::condition_variable aec_cv_;
    xz_aec_t* xz_aec_ = nullptr;
    StackType_t* aec_task_stack_ = nullptr;
    StaticTask_t* aec_task_buffer_ = nullptr;
    esp_afe_sr_data_t* afe_data_ = nullptr;
    const esp_afe_sr_iface_t* afe_iface_ = nullptr;
    StackType_t* processing_task_stack_ = nullptr;
    StaticTask_t* processing_task_buffer_ = nullptr;
    bool owns_models_ = false;
    srmodel_list_t* models_ = nullptr;
    EventGroupHandle_t event_group_ = nullptr;

    ~AfeAudioEngine();
    void EncodeWakeWordData();
};

@DTOR@
@ENC@

int main() {
    {
        AfeAudioEngine engine;
        engine.EncodeWakeWordData();
        // Give thread 1 a moment to enter esp_opus_enc_process
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        engine.wake_word_audio_cache_.samples.store(32);
        // Overlapping call MUST serialize instead of overwriting live static TCB/stack
        engine.EncodeWakeWordData();
        // Destroy immediately while second encode task is still running
    }
    for (auto& th : g_threads) {
        th.join();
    }
    assert(g_peak_tasks.load() == 1);
    assert(!g_stack_freed_while_running.load());
    return 0;
}
"""
        code = harness.replace("@DTOR@", dtor_fn).replace("@ENC@", enc_fn)
        self.compile_and_run(code, extra_flags)

    def run_partial_init_rollback_test(self, afe_cc_path: Path, extra_flags=None):
        src_text = afe_cc_path.read_text(encoding="utf-8")
        init_fn = block(src_text, "bool AfeAudioEngine::Initialize(")
        cleanup_marker = "void AfeAudioEngine::CleanupPartialInit()"
        cleanup_fn = block(src_text, cleanup_marker) if cleanup_marker in src_text else ""
        harness = r"""
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define TAG "Test"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_WN_PREFIX "wn"
#define ESP_MN_PREFIX "mn"
#define ESP_VADN_PREFIX "vadn"
#define AFE_TYPE_FD 0
#define AFE_MODE_LOW_COST 0
#define VAD_MODE_0 0
#define AFE_MEMORY_ALLOC_MORE_PSRAM 0
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_SPIRAM 2
#define pdMS_TO_TICKS(x) (x)
#define CONFIG_SEND_WAKE_WORD_DATA 0

using EventBits_t = uint32_t;
using EventGroupHandle_t = void*;
using TaskHandle_t = void*;
using StaticTask_t = int;
using StackType_t = uint8_t;
static constexpr EventBits_t kWakeWordEnabled = 1 << 0;
static constexpr EventBits_t kVoiceProcessingEnabled = 1 << 1;
static constexpr EventBits_t kAfeActive = 1 << 2;
static constexpr size_t kProcessingTaskStackSize = 4096;
static constexpr bool kUseAfeForVoiceProcessing = false;

struct srmodel_list_t { int num = 0; char* model_name[2] = {nullptr, nullptr}; };
struct xz_aec_t {};
struct xz_aec_config_t {};
struct esp_afe_sr_data_t {};
struct afe_config_t {
    bool aec_init = false;
    bool ns_init = false;
    bool vad_init = false;
    int vad_mode = 0;
    int vad_min_noise_ms = 0;
    char* vad_model_name = nullptr;
    bool wakenet_init = false;
    char* wakenet_model_name = nullptr;
    char* wakenet_model_name_2 = nullptr;
    bool agc_init = false;
    int memory_alloc_mode = 0;
};
struct VoiceCommandSpec { std::string name; bool enabled = true; };
struct AudioCodec {
    int input_channels() const { return 1; }
    bool input_reference() const { return false; }
};

static int g_srmodel_init_calls = 0;
static int g_srmodel_deinit_calls = 0;
static int g_xz_wake_destroyed = 0;
static bool g_enable_xz_wake = false;
static bool g_multinet_init_ok = false;
static bool g_afe_create_ok = false;
static char g_mn_name[] = "mn7_cn";
static srmodel_list_t g_models;

static srmodel_list_t* esp_srmodel_init(const char*) {
    ++g_srmodel_init_calls;
    g_models.num = 1;
    g_models.model_name[0] = g_mn_name;
    return &g_models;
}
static void esp_srmodel_deinit(srmodel_list_t*) { ++g_srmodel_deinit_calls; }
static char* esp_srmodel_filter(srmodel_list_t* m, const char* pfx, const char*) {
    if (!m || m->num <= 0) return nullptr;
    if (std::strcmp(pfx, ESP_MN_PREFIX) == 0 && !g_enable_xz_wake) return g_mn_name;
    return nullptr;
}
static const char* esp_srmodel_get_wake_words(srmodel_list_t*, const char*) { return nullptr; }
static xz_aec_config_t xz_aec_default_config() { return {}; }
static xz_aec_t* xz_aec_create(const xz_aec_config_t*) { return nullptr; }
static void xz_aec_destroy(xz_aec_t*) {}
static afe_config_t* afe_config_init(const char*, srmodel_list_t*, int, int) { return new afe_config_t(); }
static void afe_config_free(afe_config_t* c) { delete c; }
static size_t heap_caps_get_free_size(int) { return 100000; }
static size_t heap_caps_get_minimum_free_size(int) { return 100000; }
static size_t heap_caps_get_largest_free_block(int) { return 65536; }
static void* heap_caps_malloc(size_t n, int) { return std::malloc(n ? n : 1); }
static void vTaskDelay(int) {}
static void vTaskDelete(void*) {}
static void xEventGroupClearBits(EventGroupHandle_t, EventBits_t) {}
static TaskHandle_t xTaskCreateStatic(void (*)(void*), const char*, size_t, void*, int, StackType_t*, StaticTask_t*) { return nullptr; }
static TaskHandle_t xTaskCreateStaticPinnedToCore(void (*)(void*), const char*, size_t, void*, int, StackType_t*, StaticTask_t*, int) { return nullptr; }

struct esp_afe_sr_iface_t {
    esp_afe_sr_data_t* (*create_from_config)(afe_config_t*);
    void (*destroy)(esp_afe_sr_data_t*);
    void (*disable_wakenet)(esp_afe_sr_data_t*);
    void (*print_pipeline)(esp_afe_sr_data_t*);
    int (*get_feed_chunksize)(esp_afe_sr_data_t*);
    int (*get_fetch_chunksize)(esp_afe_sr_data_t*);
};
static esp_afe_sr_data_t* fake_create(afe_config_t*) {
    static esp_afe_sr_data_t d;
    return g_afe_create_ok ? &d : nullptr;
}
static void fake_destroy(esp_afe_sr_data_t*) {}
static void fake_disable_wn(esp_afe_sr_data_t*) {}
static void fake_print(esp_afe_sr_data_t*) {}
static int fake_chunk(esp_afe_sr_data_t*) { return 512; }
static esp_afe_sr_iface_t g_afe_iface = {fake_create, fake_destroy, fake_disable_wn, fake_print, fake_chunk, fake_chunk};
static const esp_afe_sr_iface_t* esp_afe_handle_from_config(afe_config_t*) { return &g_afe_iface; }

struct XiaozhiWake {
    struct AssetsConfig {};
    ~XiaozhiWake() { ++g_xz_wake_destroyed; }
    static bool ParseAssetsConfig(AssetsConfig&) { return g_enable_xz_wake; }
    bool InitializeWithConfig(AudioCodec*, const AssetsConfig&) { return true; }
    void OnWakeWordDetected(std::function<void(const std::string&)>) {}
    void OnVoiceCommandDetected(std::function<void(const std::string&)>) {}
    void SetLocalCommandsActive(bool) {}
    void SetVoiceCommands(const std::vector<VoiceCommandSpec>&) {}
};
struct EspMultiNet {
    void OnWakeWordDetected(std::function<void(const std::string&)>) {}
    bool Initialize(AudioCodec*, srmodel_list_t*) { return g_multinet_init_ok; }
};

enum class WakeDetector { kNone, kEspWakeNet, kEspMultiNet, kXiaozhiWake };

struct AfeAudioEngine {
    AudioCodec* codec_ = nullptr;
    srmodel_list_t* models_ = nullptr;
    bool owns_models_ = false;
    const esp_afe_sr_iface_t* afe_iface_ = nullptr;
    esp_afe_sr_data_t* afe_data_ = nullptr;
    EventGroupHandle_t event_group_ = reinterpret_cast<EventGroupHandle_t>(1);
    TaskHandle_t processing_task_ = nullptr;
    StaticTask_t* processing_task_buffer_ = nullptr;
    StackType_t* processing_task_stack_ = nullptr;
    int frame_samples_ = 0;
    WakeDetector wake_detector_ = WakeDetector::kNone;
    std::string wake_word_model_name_;
    std::vector<std::string> wake_words_;
    std::string last_detected_wake_word_;
    std::unique_ptr<EspMultiNet> esp_multinet_;
    std::unique_ptr<XiaozhiWake> xiaozhi_wake_;
    std::vector<int16_t> input_buffer_;
    std::vector<int16_t> output_buffer_;
    std::mutex input_buffer_mutex_;
    xz_aec_t* xz_aec_ = nullptr;
    TaskHandle_t aec_task_ = nullptr;
    StaticTask_t* aec_task_buffer_ = nullptr;
    StackType_t* aec_task_stack_ = nullptr;
    std::condition_variable aec_cv_;
    std::atomic<bool> aec_stop_{false};
    std::atomic<bool> aec_task_exited_{false};
    std::function<void(const std::string&)> wake_word_detected_callback_;
    std::function<void(const std::string&)> voice_command_detected_callback_;
    std::vector<VoiceCommandSpec> voice_commands_;
    bool local_commands_active_ = false;
    std::mutex voice_commands_mutex_;

    void UpdateActiveState() {}
    void AecTask() {}
    void ProcessingTask() {}
    void CleanupPartialInit();
    bool Initialize(AudioCodec* codec, int frame_duration_ms, srmodel_list_t* models_list);
};

@CLEANUP@
@INIT@

int main() {
    AudioCodec codec;

    // 1. Parameter guards must fail cleanly without setting codec_
    {
        AfeAudioEngine engine;
        assert(!engine.Initialize(nullptr, 60, nullptr));
        assert(!engine.Initialize(&codec, 0, nullptr));
        assert(engine.codec_ == nullptr);
    }

    // 2. MultiNet init failure must deinit owned models and reset codec_ so retry does NOT falsely return true
    {
        g_srmodel_init_calls = 0;
        g_srmodel_deinit_calls = 0;
        g_enable_xz_wake = false;
        g_multinet_init_ok = false;
        AfeAudioEngine engine;
        assert(!engine.Initialize(&codec, 60, nullptr));
        assert(engine.codec_ == nullptr);
        assert(engine.wake_detector_ == WakeDetector::kNone);
        assert(g_srmodel_init_calls == 1 && g_srmodel_deinit_calls == 1);
        // Retry must re-run init and fail again instead of returning true!
        assert(!engine.Initialize(&codec, 60, nullptr));
        assert(g_srmodel_init_calls == 2 && g_srmodel_deinit_calls == 2);
    }

    // 3. XiaozhiWake succeeds then AFE create fails -> must clean up XiaozhiWake, owned models, and codec_
    {
        g_srmodel_init_calls = 0;
        g_srmodel_deinit_calls = 0;
        g_xz_wake_destroyed = 0;
        g_enable_xz_wake = true;
        g_afe_create_ok = false;
        AfeAudioEngine engine;
        assert(!engine.Initialize(&codec, 60, nullptr));
        assert(engine.codec_ == nullptr);
        assert(engine.wake_detector_ == WakeDetector::kNone);
        assert(engine.xiaozhi_wake_ == nullptr);
        assert(g_xz_wake_destroyed == 1);
        assert(g_srmodel_init_calls == 1 && g_srmodel_deinit_calls == 1);
    }

    return 0;
}
"""
        code = harness.replace("@CLEANUP@", cleanup_fn).replace("@INIT@", init_fn)
        self.compile_and_run(code, extra_flags)

    def test_afe_aec_lifecycle_safety(self):
        self.run_for_source(ROOT / "main/audio/engines/afe_audio_engine.cc")

    def test_update_active_state_serialized(self):
        self.run_update_state_race_test(ROOT / "main/audio/engines/afe_audio_engine.cc")

    def test_encode_wake_word_overlap_and_dtor_wait(self):
        self.run_encode_overlap_and_dtor_test(ROOT / "main/audio/engines/afe_audio_engine.cc")

    def test_initialize_partial_failure_rollback_and_retry(self):
        self.run_partial_init_rollback_test(ROOT / "main/audio/engines/afe_audio_engine.cc")


if __name__ == "__main__":
    unittest.main()
