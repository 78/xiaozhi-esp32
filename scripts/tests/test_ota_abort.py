"""Verify Ota::Upgrade aborts an active OTA handle when http->Read fails."""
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


class OtaAbortTest(unittest.TestCase):
    def test_aborts_ota_handle_on_http_read_error(self):
        cc = (ROOT / 'main/ota.cc').read_text(encoding='utf8')
        upgrade = block(cc, 'bool Ota::Upgrade(')
        loop = block(upgrade, 'while (true)')
        code = r"""
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_OK 0
#define OTA_WITH_SEQUENTIAL_WRITES 0
#define PAGE_SIZE 4096

using esp_err_t = int;
using esp_ota_handle_t = uint32_t;
const char* esp_err_to_name(esp_err_t) { return "ERR"; }
int64_t esp_timer_get_time() { return 0; }

struct esp_image_header_t { uint8_t bytes[24]; };
struct esp_image_segment_header_t { uint8_t bytes[8]; };
struct esp_app_desc_t { uint8_t bytes[256]; };
struct esp_partition_t { int dummy; };

struct Err { std::string ToString() const { return "read failed"; } };
struct ReadResult {
    bool ok;
    int value;
    explicit operator bool() const { return ok; }
    int operator*() const { return value; }
    Err error() const { return {}; }
};

static int g_begin_calls = 0;
static int g_abort_calls = 0;
static esp_ota_handle_t g_aborted_handle = 0;
static int g_free_calls = 0;

esp_err_t esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t* out) {
    ++g_begin_calls;
    *out = 42;
    return ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t, const void*, size_t) { return ESP_OK; }
esp_err_t esp_ota_abort(esp_ota_handle_t h) {
    ++g_abort_calls;
    g_aborted_handle = h;
    return ESP_OK;
}
void heap_caps_free(void* p) {
    ++g_free_calls;
    delete[] static_cast<char*>(p);
}

struct FakeHttp {
    std::vector<ReadResult> script;
    size_t idx = 0;
    ReadResult Read(char* dst, size_t max_len) {
        assert(idx < script.size());
        auto r = script[idx++];
        if (r.ok && r.value > 0) {
            size_t n = static_cast<size_t>(r.value) < max_len ? static_cast<size_t>(r.value) : max_len;
            std::memset(dst, 0xAA, n);
            return {true, static_cast<int>(n)};
        }
        return r;
    }
};

bool run_loop(FakeHttp* http, size_t content_length) {
    esp_partition_t part{};
    const esp_partition_t* update_partition = &part;
    esp_ota_handle_t update_handle = 0;
    bool image_header_checked = false;
    std::string image_header;
    char* buffer = new char[PAGE_SIZE];
    std::function<void(int, size_t)> callback;
    size_t buffer_offset = 0;
    size_t total_read = 0, recent_read = 0;
    auto last_calc_time = esp_timer_get_time();
    @loop
    heap_caps_free(buffer);
    return true;
}

int main() {
    // 1. Read fails before header is checked -> no esp_ota_begin, no esp_ota_abort.
    {
        g_begin_calls = g_abort_calls = g_free_calls = 0;
        g_aborted_handle = 0;
        FakeHttp http{{{false, 0}}};
        assert(!run_loop(&http, 8192));
        assert(g_begin_calls == 0);
        assert(g_abort_calls == 0);
        assert(g_free_calls == 1);
    }
    // 2. Read delivers header (triggering esp_ota_begin), then fails -> must call esp_ota_abort(42).
    {
        g_begin_calls = g_abort_calls = g_free_calls = 0;
        g_aborted_handle = 0;
        FakeHttp http{{{true, 512}, {false, 0}}};
        assert(!run_loop(&http, 8192));
        assert(g_begin_calls == 1);
        assert(g_abort_calls == 1);
        assert(g_aborted_handle == 42);
        assert(g_free_calls == 1);
    }
    return 0;
}
"""
        code = code.replace('@loop', loop)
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
