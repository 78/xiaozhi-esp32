"""Verify AfeAudioEngine XiaozhiAEC reset race, task-init cleanup, and shutdown synchronization."""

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
    def run_for_source(self, afe_cc_path: Path):
        cxx = find_cpp_compiler()
        if not cxx:
            self.skipTest("requires a host C++17 compiler or ziglang")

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
#include <functional>
#include <memory>
#include <mutex>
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
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory) / "test.cc"
            exe = src.with_suffix(".exe")
            src.write_text(code, encoding="utf-8")
            c_res = subprocess.run(
                [*cxx, "-std=c++17", "-O2", "-UNDEBUG", "-pthread", str(src), "-o", str(exe)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(c_res.returncode, 0, c_res.stderr)
            r_res = subprocess.run([str(exe)], capture_output=True, text=True, timeout=5)
            self.assertEqual(r_res.returncode, 0, r_res.stderr)

    def test_afe_aec_lifecycle_safety(self):
        self.run_for_source(ROOT / "main/audio/engines/afe_audio_engine.cc")


if __name__ == "__main__":
    unittest.main()
