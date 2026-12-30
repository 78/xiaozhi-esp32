"""Verify EspMultiNet null-handle and command_id bounds checks on host."""

import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[2]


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


def find_c_compiler():
    env_cc = os.environ.get("CC")
    if env_cc:
        parts = shlex.split(env_cc)
        if parts and shutil.which(parts[0]):
            return parts
    if shutil.which("cc"):
        return [shutil.which("cc")]
    if importlib.util.find_spec("ziglang"):
        return [sys.executable, "-m", "ziglang", "cc"]
    return None


class EspMultiNetSafetyTest(unittest.TestCase):
    def compile_and_run(self, multinet_cc_path: Path):
        cxx = find_cpp_compiler()
        if not cxx:
            self.skipTest("requires a host C++17 compiler or ziglang")

        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            stubs = {
                "esp_attr.h": "",
                "esp_log.h": "\n".join(
                    f"#define ESP_LOG{lvl}(...) ((void)0)" for lvl in "EWID"
                ),
                "esp_heap_caps.h": r"""
                    #pragma once
                    #include <cstdlib>
                    #define MALLOC_CAP_SPIRAM 1
                    #define MALLOC_CAP_INTERNAL 2
                    inline void* heap_caps_malloc(size_t n, int) { return std::malloc(n); }
                    inline void heap_caps_free(void* p) { std::free(p); }
                """,
                "esp_timer.h": r"""
                    #pragma once
                    #include <cstdint>
                    inline int64_t esp_timer_get_time() { return 0; }
                """,
                "freertos/FreeRTOS.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include <cstdint>
                    using StackType_t = uint8_t;
                    struct StaticTask_t {};
                """,
                "freertos/task.h": r"""
                    #pragma once
                    #include "freertos/FreeRTOS.h"
                    using TaskHandle_t = void*;
                    inline TaskHandle_t xTaskCreateStatic(void (*)(void*), const char*, size_t,
                                                          void*, int, StackType_t*, StaticTask_t*) {
                        return nullptr;
                    }
                    inline void vTaskDelete(void*) {}
                """,
                "model_path.h": r"""
                    #pragma once
                    struct srmodel_list_t { int num = 1; };
                    #define ESP_MN_PREFIX "mn"
                    inline srmodel_list_t* esp_srmodel_init(const char*) { return nullptr; }
                    inline void esp_srmodel_deinit(srmodel_list_t*) {}
                    inline char* esp_srmodel_filter(srmodel_list_t*, const char*, const char*) {
                        static char name[] = "mn6_cn";
                        return name;
                    }
                """,
                "esp_mn_iface.h": r"""
                    #pragma once
                    #include <cstdint>
                    struct model_iface_data_t {};
                    enum esp_mn_state_t {
                        ESP_MN_STATE_DETECTING = 0,
                        ESP_MN_STATE_DETECTED = 1,
                        ESP_MN_STATE_TIMEOUT = 2,
                    };
                    struct esp_mn_results_t {
                        int num = 0;
                        int command_id[8] = {};
                        float prob[8] = {};
                        const char* string = "";
                    };
                    struct esp_mn_iface_t {
                        model_iface_data_t* (*create)(const char*, int);
                        void (*destroy)(model_iface_data_t*);
                        void (*set_det_threshold)(model_iface_data_t*, float);
                        int (*get_samp_chunksize)(model_iface_data_t*);
                        esp_mn_state_t (*detect)(model_iface_data_t*, int16_t*);
                        esp_mn_results_t* (*get_results)(model_iface_data_t*);
                        void (*clean)(model_iface_data_t*);
                        void (*print_active_speech_commands)(model_iface_data_t*);
                    };
                """,
                "esp_mn_models.h": r"""
                    #pragma once
                    #include "esp_mn_iface.h"
                    esp_mn_iface_t* esp_mn_handle_from_name(const char*);
                """,
                "esp_mn_speech_commands.h": r"""
                    #pragma once
                    inline void esp_mn_commands_clear() {}
                    inline void esp_mn_commands_add(int, const char*) {}
                    inline void esp_mn_commands_update() {}
                """,
                "cJSON.h": r"""
                    #pragma once
                    #include <cstddef>
                    struct cJSON {
                        const char* valuestring = nullptr;
                        int valueint = 0;
                        double valuedouble = 0.0;
                    };
                    inline int cJSON_IsObject(const cJSON*) { return 0; }
                    inline int cJSON_IsString(const cJSON*) { return 0; }
                    inline int cJSON_IsNumber(const cJSON*) { return 0; }
                    inline int cJSON_IsArray(const cJSON*) { return 0; }
                    inline int cJSON_GetArraySize(const cJSON*) { return 0; }
                    inline const cJSON* cJSON_GetArrayItem(const cJSON*, int) { return nullptr; }
                    inline const cJSON* cJSON_GetObjectItem(const cJSON*, const char*) { return nullptr; }
                    inline const cJSON* cJSON_GetObjectItemCaseSensitive(const cJSON*, const char*) { return nullptr; }
                    inline cJSON* cJSON_ParseWithLength(const char*, size_t) { return nullptr; }
                    inline void cJSON_Delete(cJSON*) {}
                """,
                "assets.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include <string>
                    class Assets {
                    public:
                        static Assets& GetInstance() { static Assets a; return a; }
                        bool GetBundleData(const std::string&, const void*&, size_t&) { return false; }
                        bool GetAssetData(const std::string&, void*&, size_t&) { return false; }
                    };
                """,
                "runtime/bundle/bundle.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include "cJSON.h"
                    struct bundle_t {};
                    inline bool bundle_open(const void*, size_t, bundle_t*) { return false; }
                    inline const cJSON* bundle_meta(const bundle_t*) { return nullptr; }
                    inline void bundle_close(bundle_t*) {}
                """,
                "audio_codec.h": r"""
                    #pragma once
                    class AudioCodec {
                    public:
                        virtual ~AudioCodec() = default;
                        virtual int input_channels() const { return 1; }
                    };
                """,
                "audio_service.h": r"""
                    #pragma once
                    #include <cstdint>
                    #define AS_OPUS_ENC_CONFIG() {}
                    #define ESP_AUDIO_ERR_OK 0
                    struct esp_opus_enc_config_t {};
                    struct esp_audio_enc_in_frame_t { uint8_t* buffer = nullptr; int len = 0; };
                    struct esp_audio_enc_out_frame_t { uint8_t* buffer = nullptr; int len = 0; int encoded_bytes = 0; };
                    inline int esp_opus_enc_open(esp_opus_enc_config_t*, size_t, void** h) { *h = nullptr; return -1; }
                    inline void esp_opus_enc_get_frame_size(void*, int* fs, int* os) { *fs = 1920; *os = 128; }
                    inline int esp_opus_enc_process(void*, esp_audio_enc_in_frame_t*, esp_audio_enc_out_frame_t*) { return -1; }
                    inline void esp_opus_enc_close(void*) {}
                """,
                "system_info.h": r"""
                    #pragma once
                    #include <cassert>
                    #include "esp_heap_caps.h"
                    #include "esp_timer.h"
                """,
                "wake_word.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include <cstdint>
                    #include <functional>
                    #include <string>
                    #include <vector>
                    class WakeWord {
                    public:
                        virtual ~WakeWord() = default;
                        virtual std::vector<std::string> GetWakeWords() const { return {}; }
                    };
                """,
            }

            for rel, content in stubs.items():
                path = build / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(textwrap.dedent(content), encoding="utf-8")

            driver = build / "driver.cc"
            driver.write_text(
                textwrap.dedent(
                    r"""
                    #define private public
                    #include "esp_multinet.h"
                    #undef private

                    #include <cassert>
                    #include <cstring>
                    #include <iostream>
                    #include <string>
                    #include <vector>

                    static bool g_return_null_iface = false;
                    static bool g_return_null_data = false;
                    static bool g_return_null_results = false;
                    static int g_clean_calls = 0;
                    static int g_destroy_calls = 0;
                    static int g_chunksize = 4;
                    static esp_mn_state_t g_detect_state = ESP_MN_STATE_DETECTING;
                    static esp_mn_results_t g_results = {};

                    static model_iface_data_t g_fake_data = {};

                    static model_iface_data_t* fake_create(const char*, int) {
                        return g_return_null_data ? nullptr : &g_fake_data;
                    }
                    static void fake_destroy(model_iface_data_t*) { ++g_destroy_calls; }
                    static void fake_set_thr(model_iface_data_t*, float) {}
                    static int fake_chunksize(model_iface_data_t*) { return g_chunksize; }
                    static esp_mn_state_t fake_detect(model_iface_data_t*, int16_t*) {
                        return g_detect_state;
                    }
                    static esp_mn_results_t* fake_get_results(model_iface_data_t*) {
                        return g_return_null_results ? nullptr : &g_results;
                    }
                    static void fake_clean(model_iface_data_t*) { ++g_clean_calls; }
                    static void fake_print(model_iface_data_t*) {}

                    static esp_mn_iface_t g_iface = {
                        fake_create,
                        fake_destroy,
                        fake_set_thr,
                        fake_chunksize,
                        fake_detect,
                        fake_get_results,
                        fake_clean,
                        fake_print,
                    };

                    esp_mn_iface_t* esp_mn_handle_from_name(const char*) {
                        return g_return_null_iface ? nullptr : &g_iface;
                    }

                    WakeWordAudioCache::~WakeWordAudioCache() = default;
                    bool WakeWordAudioCache::Initialize(size_t) { return true; }
                    void WakeWordAudioCache::Store(const int16_t*, size_t) {}
                    size_t WakeWordAudioCache::Read(size_t, int16_t*, size_t) const { return 0; }
                    size_t WakeWordAudioCache::Size() const { return 0; }
                    void WakeWordAudioCache::Clear() {}

                    static void reset_state() {
                        g_return_null_iface = false;
                        g_return_null_data = false;
                        g_return_null_results = false;
                        g_clean_calls = 0;
                        g_destroy_calls = 0;
                        g_chunksize = 4;
                        g_detect_state = ESP_MN_STATE_DETECTING;
                        g_results = {};
                    }

                    int main(int argc, char** argv) {
                        assert(argc == 2);
                        std::string mode = argv[1];
                        srmodel_list_t models;
                        AudioCodec codec;
                        std::vector<int16_t> samples = {1, 2, 3, 4};

                        if (mode == "null-iface") {
                            reset_state();
                            g_return_null_iface = true;
                            EspMultiNet mn;
                            assert(!mn.Initialize(&codec, &models));
                            assert(mn.multinet_ == nullptr);
                            assert(mn.multinet_model_data_ == nullptr);
                        } else if (mode == "null-data") {
                            reset_state();
                            g_return_null_data = true;
                            EspMultiNet mn;
                            assert(!mn.Initialize(&codec, &models));
                            assert(mn.multinet_ == nullptr);
                            assert(mn.multinet_model_data_ == nullptr);
                        } else if (mode == "null-results") {
                            reset_state();
                            g_return_null_results = true;
                            g_detect_state = ESP_MN_STATE_DETECTED;
                            EspMultiNet mn;
                            assert(mn.Initialize(&codec, &models));
                            mn.Start();
                            mn.FeedMono(samples.data(), samples.size());
                            assert(g_clean_calls == 1);
                        } else if (mode == "oob-command-id") {
                            reset_state();
                            g_detect_state = ESP_MN_STATE_DETECTED;
                            EspMultiNet mn;
                            assert(mn.Initialize(&codec, &models));
                            mn.commands_.push_back({"ni hao", "你好", "wake"});
                            std::string detected;
                            mn.OnWakeWordDetected([&](const std::string& w) { detected = w; });
                            g_results.num = 4;
                            g_results.command_id[0] = 0;
                            g_results.command_id[1] = -1;
                            g_results.command_id[2] = 2;
                            g_results.command_id[3] = 1;
                            g_results.string = "ni hao";
                            mn.Start();
                            mn.FeedMono(samples.data(), samples.size());
                            assert(g_clean_calls == 1);
                            assert(detected == "你好");
                        } else if (mode == "empty-commands-oob") {
                            reset_state();
                            g_detect_state = ESP_MN_STATE_DETECTED;
                            EspMultiNet mn;
                            assert(mn.Initialize(&codec, &models));
                            g_results.num = 1;
                            g_results.command_id[0] = 1;
                            g_results.string = "stale";
                            mn.Start();
                            mn.FeedMono(samples.data(), samples.size());
                            assert(g_clean_calls == 1);
                        } else if (mode == "zero-chunksize") {
                            reset_state();
                            g_chunksize = 0;
                            EspMultiNet mn;
                            assert(mn.Initialize(&codec, &models));
                            mn.Start();
                            mn.FeedMono(samples.data(), samples.size());
                        } else {
                            return 2;
                        }
                        return 0;
                    }
                    """
                ),
                encoding="utf-8",
            )

            exe = build / "esp_multinet_safety_test"
            cmd = [
                *cxx,
                "-std=c++17",
                "-O2",
                "-UNDEBUG",
                f"-I{build}",
                f"-I{ROOT / 'main/audio/wake_words'}",
                str(driver),
                str(multinet_cc_path),
                "-o",
                str(exe),
            ]
            compile_res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(compile_res.returncode, 0, compile_res.stderr)

            for mode in (
                "null-iface",
                "null-data",
                "null-results",
                "oob-command-id",
                "empty-commands-oob",
                "zero-chunksize",
            ):
                with self.subTest(mode=mode):
                    run_res = subprocess.run([str(exe), mode], capture_output=True, text=True, timeout=5)
                    self.assertEqual(
                        run_res.returncode,
                        0,
                        f"mode={mode} failed (rc={run_res.returncode}): {run_res.stderr}",
                    )

    def test_multinet_null_and_bounds_safety(self):
        self.compile_and_run(ROOT / "main/audio/wake_words/esp_multinet.cc")


if __name__ == "__main__":
    unittest.main()
