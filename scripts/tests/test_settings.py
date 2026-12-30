"""Run the production Settings class on the host against an NVS stub that can fail."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]

NVS_STUB = r'''
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
using esp_err_t = int;
using nvs_handle_t = uint32_t;
enum { NVS_READONLY, NVS_READWRITE };
enum {
    ESP_OK,
    ESP_ERR_NVS_NOT_FOUND = 0x1102,
    ESP_ERR_NVS_NOT_ENOUGH_SPACE = 0x1105,
    ESP_ERR_NVS_KEY_TOO_LONG = 0x1109,
};
#define ESP_ERROR_CHECK(x) do { if ((x) != ESP_OK) abort(); } while (0)
inline const char* esp_err_to_name(esp_err_t) { return "error"; }
inline std::map<std::string, std::string> stored;
inline bool full = false;
inline int commits = 0;
inline esp_err_t nvs_open(const char*, int, nvs_handle_t* handle) { *handle = 1; return ESP_OK; }
inline void nvs_close(nvs_handle_t) {}
inline esp_err_t nvs_commit(nvs_handle_t) {
    ++commits;
    return full ? ESP_ERR_NVS_NOT_ENOUGH_SPACE : ESP_OK;
}
inline esp_err_t nvs_write(const char* key, const std::string& value) {
    if (strlen(key) > 15) return ESP_ERR_NVS_KEY_TOO_LONG;
    if (full) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    stored[key] = value;
    return ESP_OK;
}
inline esp_err_t nvs_set_str(nvs_handle_t, const char* key, const char* value) {
    return nvs_write(key, value);
}
inline esp_err_t nvs_set_i32(nvs_handle_t, const char* key, int32_t value) {
    return nvs_write(key, std::to_string(value));
}
inline esp_err_t nvs_set_u8(nvs_handle_t, const char* key, uint8_t value) {
    return nvs_write(key, std::to_string(value));
}
inline esp_err_t nvs_get_str(nvs_handle_t, const char* key, char* value, size_t* length) {
    auto it = stored.find(key);
    if (it == stored.end()) return ESP_ERR_NVS_NOT_FOUND;
    *length = it->second.size() + 1;
    if (value != nullptr) memcpy(value, it->second.c_str(), *length);
    return ESP_OK;
}
inline esp_err_t nvs_get_i32(nvs_handle_t, const char* key, int32_t* value) {
    auto it = stored.find(key);
    if (it == stored.end()) return ESP_ERR_NVS_NOT_FOUND;
    *value = std::stoi(it->second);
    return ESP_OK;
}
inline esp_err_t nvs_get_u8(nvs_handle_t handle, const char* key, uint8_t* value) {
    int32_t number = 0;
    auto err = nvs_get_i32(handle, key, &number);
    *value = static_cast<uint8_t>(number);
    return err;
}
inline esp_err_t nvs_erase_key(nvs_handle_t, const char* key) {
    if (full) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    return stored.erase(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
inline esp_err_t nvs_erase_all(nvs_handle_t) {
    if (full) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    stored.clear();
    return ESP_OK;
}
'''

LOG_STUB = r'''
#pragma once
#include <cstdio>
#include <string>
inline std::string errors;
#define ESP_LOGE(tag, format, ...) do { \
    char line[256]; \
    snprintf(line, sizeof(line), format "\n", __VA_ARGS__); \
    errors += line; \
} while (0)
#define ESP_LOGW(...) ((void)0)
'''

MAIN = r'''
#include "main/settings.cc"
#include <cassert>
int main() {
    {
        Settings settings("mqtt", true);
        settings.SetString("endpoint", "host");
        settings.SetString("sixteen_char_key", "secret");  // one over the NVS limit
        settings.SetInt("sixteen_char_key", 1);
        settings.SetBool("sixteen_char_key", true);
        settings.SetInt("keepalive", 240);
        settings.SetBool("enabled", true);
        settings.EraseKey("missing");
    }
    assert(commits == 1 && stored.size() == 3);
    assert(errors.find("mqtt/sixteen_char_key") != std::string::npos);
    assert(errors.find("secret") == std::string::npos);  // values can be credentials

    full = true;
    errors.clear();
    {
        Settings settings("mqtt", true);
        settings.SetString("endpoint", "other");
        settings.EraseKey("endpoint");
        settings.EraseAll();
    }
    assert(commits == 1);  // nothing was written, so nothing to commit
    assert(!errors.empty());

    full = false;
    errors.clear();
    {
        Settings settings("mqtt", true);
        assert(settings.GetString("endpoint") == "host");
        assert(settings.GetInt("keepalive") == 240 && settings.GetBool("enabled"));
        settings.SetInt("keepalive", 60);
        full = true;  // the commit itself fails
    }
    assert(commits == 2 && errors.find("mqtt/commit") != std::string::npos);
}
'''


@unittest.skipUnless(shutil.which('c++'), 'requires a host C++ compiler')
class SettingsTest(unittest.TestCase):
    def test_write_errors_do_not_abort(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory)
            (path / 'nvs_flash.h').write_text(NVS_STUB, encoding='utf8')
            (path / 'esp_log.h').write_text(LOG_STUB, encoding='utf8')
            (path / 'test.cc').write_text(MAIN, encoding='utf8')
            build = subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                                    '-I', str(path), '-I', str(ROOT), str(path / 'test.cc'),
                                    '-o', str(path / 'test')], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            result = subprocess.run([str(path / 'test')], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
