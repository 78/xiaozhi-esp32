"""Verify XiaozhiWake JSON/NVS config parsing (sensitivity_offset, token bounds, pronunciation)."""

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


def find_compiler(env_key, fallback, zig_sub):
    val = os.environ.get(env_key)
    if val:
        parts = shlex.split(val)
        if parts and shutil.which(parts[0]):
            return parts
    if shutil.which(fallback):
        return [shutil.which(fallback)]
    if importlib.util.find_spec("ziglang"):
        return [sys.executable, "-m", "ziglang", zig_sub]
    return None


class XiaozhiWakeConfigTest(unittest.TestCase):
    def run_for_source(self, wake_h_path: Path, wake_cc_path: Path):
        cxx = find_compiler("CXX", "c++", "c++")
        cc = find_compiler("CC", "cc", "cc")
        if not cxx or not cc:
            self.skipTest("requires host C/C++17 compiler or ziglang")

        cjson_dir = ROOT / "managed_components/espressif__cjson/cJSON"
        wake_comp_dir = Path(
            os.environ.get("XIAOZHI_WAKE_DIR", str(ROOT / "managed_components/78__xiaozhi-wake"))
        )
        if not (cjson_dir / "cJSON.c").is_file() or not (wake_comp_dir / "src/xz_wake_vocab.c").is_file():
            self.skipTest("requires managed_components cjson and 78__xiaozhi-wake")
        if "prefix_defer_frames" not in (wake_comp_dir / "include/xz_wake_decoder.h").read_text(encoding="utf-8"):
            self.skipTest("requires 78__xiaozhi-wake >= 0.2.3 (with prefix_defer_frames)")

        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            stubs = {
                "esp_heap_caps.h": r"""
                    #pragma once
                    #include <cstdlib>
                    #define MALLOC_CAP_SPIRAM 1
                    #define MALLOC_CAP_INTERNAL 2
                    #define MALLOC_CAP_8BIT 4
                    inline void* heap_caps_malloc(size_t n, int) { return std::malloc(n); }
                    inline void* heap_caps_aligned_alloc(size_t, size_t n, int) { return std::malloc(n); }
                    inline void heap_caps_free(void* p) { std::free(p); }
                """,
                "esp_log.h": "\n".join(
                    f"#define ESP_LOG{lvl}(...) ((void)0)" for lvl in "EWID"
                ) + "\n#include <cstdint>\ninline uint32_t esp_log_timestamp() { return 0; }\n",
                "assets.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include <string>
                    extern std::string g_index_json;
                    class Assets {
                    public:
                        static Assets& GetInstance() { static Assets a; return a; }
                        bool GetBundleData(const std::string&, const void*&, size_t&) { return false; }
                        bool GetAssetData(const std::string& name, void*& ptr, size_t& size) {
                            if (name == "index.json") {
                                ptr = g_index_json.data();
                                size = g_index_json.size();
                                return true;
                            }
                            if (name == "xiaozhi_wake.xzwk") {
                                static char dummy[16] = {};
                                ptr = dummy;
                                size = sizeof(dummy);
                                return true;
                            }
                            return false;
                        }
                    };
                """,
                "runtime/bundle/bundle.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include "cJSON.h"
                    struct bundle_t {};
                    struct bundle_entry_t { const void* data = nullptr; size_t size = 0; };
                    inline bool bundle_open(const void*, size_t, bundle_t*) { return false; }
                    inline const cJSON* bundle_meta(const bundle_t*) { return nullptr; }
                    inline bool bundle_find_entry(const bundle_t*, const char*, bundle_entry_t*) { return false; }
                    inline void bundle_close(bundle_t*) {}
                """,
                "settings.h": r"""
                    #pragma once
                    #include <string>
                    extern std::string g_nvs_json;
                    class Settings {
                    public:
                        Settings(const std::string&, bool) {}
                        std::string GetString(const std::string&) { return g_nvs_json; }
                    };
                """,
                "audio_service.h": "#pragma once\n",
                "voice_command.h": r"""
                    #pragma once
                    #include <cstdint>
                    #include <string>
                    #include <vector>
                    struct VoiceCommandSpec {
                        std::string name;
                        std::string pronunciation;
                        std::vector<uint16_t> tokens;
                        float threshold = -100.0f;
                        float sensitivity_offset = 0.0f;
                        bool enabled = true;
                    };
                """,
                "wake_word.h": r"""
                    #pragma once
                    #include <cstddef>
                    #include <cstdint>
                    #include <functional>
                    #include <string>
                    #include <vector>
                    struct srmodel_list_t {};
                    class AudioCodec {
                    public:
                        virtual ~AudioCodec() = default;
                        virtual int input_channels() const { return 1; }
                    };
                    class WakeWord {
                    public:
                        virtual ~WakeWord() = default;
                        virtual bool Initialize(AudioCodec*, srmodel_list_t*) = 0;
                        virtual void Feed(const std::vector<int16_t>&) = 0;
                        virtual void OnWakeWordDetected(std::function<void(const std::string&)>) = 0;
                        virtual void Start() = 0;
                        virtual void Stop() = 0;
                        virtual size_t GetFeedSize() = 0;
                        virtual void EncodeWakeWordData() = 0;
                        virtual bool GetWakeWordOpus(std::vector<uint8_t>&) = 0;
                        virtual const std::string& GetLastDetectedWakeWord() const = 0;
                        virtual std::vector<std::string> GetWakeWords() const = 0;
                    };
                """,
            }
            for rel, content in stubs.items():
                p = build / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(textwrap.dedent(content), encoding="utf-8")

            cjson_obj = build / "cjson.o"
            subprocess.run(
                [*cc, "-std=c99", "-O2", f"-I{cjson_dir}", "-c", str(cjson_dir / "cJSON.c"), "-o", str(cjson_obj)],
                check=True, capture_output=True, text=True,
            )
            wake_objs = []
            for c_name in ("xz_wake.c", "xz_wake_fbank.c", "xz_wake_net.c", "xz_wake_decoder.c", "xz_wake_vocab.c"):
                obj = build / f"{c_name}.o"
                subprocess.run(
                    [*cc, "-std=c99", "-O2", f"-I{wake_comp_dir / 'include'}", "-c",
                     str(wake_comp_dir / "src" / c_name), "-o", str(obj)],
                    check=True, capture_output=True, text=True,
                )
                wake_objs.append(str(obj))

            driver = build / "driver.cc"
            driver.write_text(
                textwrap.dedent(
                    r"""
                    #include <cassert>
                    #include <cmath>
                    #include <string>
                    #include "xiaozhi_wake.h"

                    std::string g_index_json;
                    std::string g_nvs_json;

                    int main() {
                        // 1. Per-keyword sensitivity_offset, token bounds, and pronunciation parsing
                        g_index_json = R"({
                            "xiaozhi_wake": {
                                "model": "xiaozhi_wake.xzwk",
                                "enable_fuzzy": true,
                                "keywords": [
                                    { "text": "good_tokens", "tokens": [216, 115, 345, 387], "sensitivity_offset": 0.25 },
                                    { "text": "bad_neg", "tokens": [216, -1, 345] },
                                    { "text": "bad_oob", "tokens": [216, 9999, 345] },
                                    { "text": "by_pron", "pronunciation": "ni hao xiao zhi", "sensitivity_offset": -0.15 },
                                    { "text": "bad_pron", "pronunciation": "notapinyin123" }
                                ]
                            }
                        })";
                        g_nvs_json.clear();

                        XiaozhiWake::AssetsConfig cfg;
                        assert(XiaozhiWake::ParseAssetsConfig(cfg));
                        assert(cfg.keywords.size() == 2);

                        assert(cfg.keywords[0].text == "good_tokens");
                        assert(std::fabs(cfg.keywords[0].sensitivity_offset - 0.25f) < 1e-4f);

                        assert(cfg.keywords[1].text == "by_pron");
                        assert(cfg.keywords[1].tokens.size() == 4);
                        assert(cfg.keywords[1].tokens[0] == 216);
                        assert(cfg.keywords[1].tokens[1] == 115);
                        assert(cfg.keywords[1].tokens[2] == 345);
                        assert(cfg.keywords[1].tokens[3] == 387);
                        assert(std::fabs(cfg.keywords[1].sensitivity_offset - (-0.15f)) < 1e-4f);
                        assert(!cfg.keywords[1].alt_tokens.empty());
                        return 0;
                    }
                    """
                ),
                encoding="utf-8",
            )
            exe = build / "test_wake_cfg.exe"
            c_res = subprocess.run(
                [
                    *cxx, "-std=c++20", "-O2", "-UNDEBUG",
                    f"-I{build}", f"-I{wake_h_path.parent}", f"-I{cjson_dir}",
                    f"-I{wake_comp_dir / 'include'}",
                    str(driver), str(wake_cc_path), str(cjson_obj), *wake_objs,
                    "-lm", "-o", str(exe),
                ],
                capture_output=True, text=True,
            )
            self.assertEqual(c_res.returncode, 0, c_res.stderr)
            r_res = subprocess.run([str(exe)], capture_output=True, text=True, timeout=5)
            self.assertEqual(r_res.returncode, 0, r_res.stderr)

    def test_wake_json_config_parsing(self):
        self.run_for_source(
            ROOT / "main/audio/wake_words/xiaozhi_wake.h",
            ROOT / "main/audio/wake_words/xiaozhi_wake.cc",
        )


if __name__ == "__main__":
    unittest.main()
