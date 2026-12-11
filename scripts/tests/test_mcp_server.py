"""Host tests for the real MCP dispatcher (C++23, libcjson-dev, libmbedtls-dev)."""

import json
import os
import shlex
import shutil
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


class McpServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("requires a host C++23 compiler")
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        build = Path(cls.directory.name)
        # Compile the firmware's dispatcher and tools with host platform stubs
        # and the real cJSON parser/serializer.
        stubs = {
            "platform.h": r'''
                #pragma once
                #define _APPLICATION_H_
                #define SETTINGS_H
                #define BOARD_NAME "host-test"
                #include <cstdlib>
                #include <cstring>
                #include <functional>
                #include <iostream>
                #include <string>
                #include <utility>
                #include <vector>
                class Application {
                public:
                    std::vector<std::function<void()>> pending;
                    static Application& GetInstance() {
                        static Application app;
                        return app;
                    }
                    void Schedule(std::function<void()> fn) {
                        pending.push_back(std::move(fn));
                    }
                    void Drain() {
                        while (!pending.empty()) {
                            auto tasks = std::move(pending);
                            pending.clear();
                            for (auto& task : tasks) task();
                        }
                    }
                    void SendMcpMessage(const std::string& payload) {
                        std::cout << "default\t" << payload << '\n';
                    }
                    void Reboot() { std::abort(); }
                    bool UpgradeFirmware(const std::string&) { std::abort(); }
                };
                class Settings {
                public:
                    Settings(const std::string&, bool = false) {}
                    int GetInt(const std::string&, int fallback) { return fallback; }
                    bool GetBool(const std::string&, bool fallback) { return fallback; }
                    std::string GetString(const std::string&, const std::string& fallback) {
                        return fallback;
                    }
                    void SetInt(const std::string&, int) {}
                    void SetString(const std::string&, const std::string&) {}
                };
                inline void vTaskDelay(int) { std::abort(); }
                #define pdMS_TO_TICKS(value) (value)
            ''',
            "esp_system.h": r'''
                #pragma once
                #include <cstdlib>
                [[noreturn]] inline void esp_system_abort(const char*) { std::abort(); }
            ''',
            "esp_err.h": r'''
                #pragma once
                using esp_err_t = int;
                constexpr esp_err_t ESP_OK = 0, ESP_ERR_INVALID_ARG = 1, ESP_ERR_NVS_NOT_FOUND = 2;
            ''',
            "esp_log.h": "\n".join(
                f"#define ESP_LOG{level}(...) ((void)0)" for level in "EWID"
            ),
            "esp_heap_caps.h": "",
            "nvs.h": r'''
                #pragma once
                #include "esp_err.h"
                using nvs_handle_t = unsigned;
                constexpr int NVS_READONLY = 0, NVS_READWRITE = 1;
                inline std::string saved_tavily_key, saved_firecrawl_key, saved_searchapi_key;
                inline std::string& SavedKey(std::string_view key) {
                    if (key.size() > 15) std::abort();  // NVS_KEY_NAME_MAX_SIZE - 1
                    if (key == "tavily_api_key") return saved_tavily_key;
                    if (key == "firecrawl_key") return saved_firecrawl_key;
                    if (key == "searchapi_key") return saved_searchapi_key;
                    std::abort();
                }
                inline int nvs_open(const char*, int, nvs_handle_t* nvs) {
                    *nvs = 1;
                    return ESP_OK;
                }
                inline int nvs_get_str(nvs_handle_t, const char* key, char* buffer, size_t* size) {
                    const auto& saved = SavedKey(key);
                    if (saved.empty() || saved.size() >= *size) return 1;
                    std::memcpy(buffer, saved.c_str(), saved.size() + 1);
                    *size = saved.size() + 1;
                    return ESP_OK;
                }
                inline void nvs_close(nvs_handle_t) {}
                inline int nvs_set_str(nvs_handle_t, const char* key, const char* value) {
                    SavedKey(key) = value;
                    return ESP_OK;
                }
                inline int nvs_erase_key(nvs_handle_t, const char* key) {
                    SavedKey(key).clear();
                    return ESP_OK;
                }
                inline int nvs_commit(nvs_handle_t) { return ESP_OK; }
            ''',
            "esp_app_desc.h": r'''
                struct esp_app_desc_t { const char* version; };
                inline const esp_app_desc_t* esp_app_get_description() {
                    static esp_app_desc_t desc{"test"};
                    return &desc;
                }
            ''',
            "board.h": r'''
                #pragma once
                #include <cstdint>
                #include <cstdlib>
                #include <memory>
                #include <string>
                struct AudioCodec { void SetOutputVolume(int) { std::abort(); } };
                struct Backlight { void SetBrightness(uint8_t, bool) { std::abort(); } };
                #include "camera.h"
                struct NetworkError {
                    std::string ToString() const { return "host-test network error"; }
                };
                template <typename T> using NetworkResult = std::expected<T, NetworkError>;
                class Http {
                public:
                    void SetTimeout(int value) { if (value != 8000) std::abort(); }
                    void SetHeader(const std::string& name, const std::string& value) {
                        if (name == "Authorization") authorization = value;
                    }
                    void SetContent(std::string value) { body = std::move(value); }
                    NetworkResult<void> Open(const std::string& method, const std::string& url) {
                        if (method == "GET") {
                            // SearchApi: the query is percent-encoded into the URL, the key
                            // travels only in the Authorization header, and nothing is posted.
                            const bool searchapi =
                                url == "https://www.searchapi.io/api/v1/search"
                                       "?engine=google_light&num=3&q=sample%20query" &&
                                authorization == "Bearer sa-host-test" && body.empty();
                            if (!searchapi || url.find("sa-host-test") != std::string::npos) {
                                std::abort();
                            }
                            sample = kSearchApiSample;
                            return {};
                        }
                        const bool tavily = url == "https://api.tavily.com/search" &&
                                            authorization == "Bearer tvly-host-test";
                        const bool firecrawl =
                            url == "https://api.firecrawl.dev/v2/search" &&
                            authorization == "Bearer fc-host-test" &&
                            body.find("\"origin\":\"xiaozhi-esp32\"") != std::string::npos;
                        if (method != "POST" || !(tavily || firecrawl) ||
                            body.find("tvly-host-test") != std::string::npos ||
                            body.find("fc-host-test") != std::string::npos ||
                            body.find("\"query\":\"sample\"") == std::string::npos) std::abort();
                        sample = firecrawl ? kFirecrawlSample : kTavilySample;
                        return {};
                    }
                    NetworkResult<int> Read(char* buffer, size_t size) {
                        if (read) return 0;
                        read = true;
                        if (sample.size() > size) std::abort();
                        std::memcpy(buffer, sample.data(), sample.size());
                        return sample.size();
                    }
                    NetworkResult<int> GetStatusCode() { return 200; }
                    void Close() {}
                private:
                    static constexpr std::string_view kTavilySample =
                        R"({"answer":"host Tavily result","results":[]})";
                    static constexpr std::string_view kFirecrawlSample =
                        R"({"success":true,"data":{"web":[{"title":"Host Firecrawl result",)"
                        R"("url":"https://example.com/","description":"host snippet"}]}})";
                    static constexpr std::string_view kSearchApiSample =
                        R"({"search_metadata":{"status":"Success"},"organic_results":[{)"
                        R"("position":1,"title":"Host SearchApi result",)"
                        R"("link":"https://example.net/","snippet":"host snippet"}]})";
                    std::string_view sample;
                    bool read = false;
                    std::string authorization, body;
                };
                class NetworkInterface {
                public:
                    std::unique_ptr<Http> CreateHttp(int) { return std::make_unique<Http>(); }
                };
                struct HostCamera : Camera {
                    std::string legacy_url, legacy_token;
                    int captures = 0;
                    void SetExplainUrl(const std::string& url, const std::string& token) override {
                        legacy_url = url; legacy_token = token;
                    }
                    bool Capture() override { ++captures; return true; }
                    bool SetHMirror(bool) override { return true; }
                    bool SetVFlip(bool) override { return true; }
                    std::expected<std::string, std::string> Explain(const std::string& question) override {
                        return Explain(question, legacy_url, legacy_token);
                    }
                    std::expected<std::string, std::string> Explain(
                        const std::string& question, const std::string& url,
                        const std::string& token) override {
                        if (url == "https://fail.example/") {
                            return std::unexpected("Upload failed");
                        }
                        return url + "|" + token + "|" + question;
                    }
                };
                class Board {
                public:
                    static Board& GetInstance() { static Board board; return board; }
                    std::string GetDeviceStatusJson() { std::abort(); }
                    std::string GetSystemInfoJson() { std::abort(); }
                    AudioCodec* GetAudioCodec() { std::abort(); }
                    Backlight* GetBacklight() { return nullptr; }
                    NetworkInterface* GetNetwork() {
                        static NetworkInterface network;
                        return &network;
                    }
                    HostCamera* GetCamera() {
                        static HostCamera camera;
                        return &camera;
                    }
                };
            ''',
            "display.h": "",
            "lvgl_image.h": "",
            "lvgl_theme.h": "",
        }
        for name, contents in stubs.items():
            (build / name).write_text(textwrap.dedent(contents), encoding="utf-8")
        driver = build / "driver.cc"
        driver.write_text(textwrap.dedent(r'''
            #include "mcp_server.h"
            #include "mcp_tools.h"
            #include "press_to_talk_mcp_tool.h"
            #include "board.h"
            #include "nvs.h"
            int main(int argc, char** argv) {
                auto& server = McpServer::GetInstance();
                const std::string mode = argc > 2 ? argv[2] : "";
                PressToTalkMcpTool press_to_talk;
                if (mode != "empty" && mode != "user-only") {
                    press_to_talk.Initialize();
                    server.AddTool("test.error", "Return a tool error",
                        PropertyList({Property("message", kPropertyTypeString)}),
                        [](const PropertyList& args) -> ToolResult {
                            return std::unexpected(args["message"].value<std::string>());
                        });
                    server.AddTool("test.integer", "Return integer",
                        PropertyList({Property("value", kPropertyTypeInteger)}),
                        [](const PropertyList& args) -> ToolResult {
                            return args["value"].value<int>();
                        });
                    server.AddTool("test.number", "Return number",
                        PropertyList({Property("value", kPropertyTypeNumber, 0.5, -1.0, 1.0)}),
                        [](const PropertyList& args) -> ToolResult {
                            char text[32];
                            snprintf(text, sizeof(text), "%g", args["value"].value<double>());
                            return std::string(text);
                        });
                    server.AddTool("test.image", "Return image", PropertyList(),
                        [](const PropertyList&) -> ToolResult {
                            return new ImageContent("image/jpeg", "abc");
                        });
                    server.AddTool("test.captures", "Capture count", PropertyList(),
                        [](const PropertyList&) -> ToolResult {
                            return Board::GetInstance().GetCamera()->captures;
                        });
                    server.AddTool("self.camera.take_photo", "Take photo",
                        PropertyList({Property("question", kPropertyTypeString)}),
                        [](const PropertyList& args, const McpRequestContext& context) -> ToolResult {
                            auto camera = Board::GetInstance().GetCamera();
                            camera->Capture();
                            auto question = args["question"].value<std::string>();
                            auto value = context.vision
                                ? camera->Explain(question, context.vision->url, context.vision->token)
                                : camera->Explain(question);
                            if (!value) return std::unexpected(value.error());
                            return *value;
                        });
                }
                if (mode != "empty") {
                    server.AddUserOnlyTool("test.user", "User-only", PropertyList(),
                        [](const PropertyList&) -> ToolResult { return true; });
                }
                if (mode == "pages") {
                    for (int i = 0; i < 40; ++i) {
                        server.AddTool("page." + std::to_string(i), std::string(700, 'x'), PropertyList(),
                            [](const PropertyList&) -> ToolResult { return true; });
                    }
                }
                if (mode == "numbers") {
                    server.AddTool("test.sum_bounds", "Number bounded below by 0.1 + 0.2",
                        PropertyList({Property("value", kPropertyTypeNumber, 0.1 + 0.2, 1.0)}),
                        [](const PropertyList&) -> ToolResult { return true; });
                    // Mixed integer and floating-point literals.
                    server.AddTool("test.mixed", "Mixed literals",
                        PropertyList({Property("gain", kPropertyTypeNumber, 0.5, 0, 1),
                                      Property("lower", kPropertyTypeNumber, 0, 0.5)}),
                        [](const PropertyList&) -> ToolResult { return true; });
                }
                if (mode == "property-api") {
                    Property gain("gain", kPropertyTypeNumber, 0.0, 1.0);
                    if (!gain.has_range() || gain.number_min_value() != 0.0 ||
                        gain.number_max_value() != 1.0) return 1;
                    Property half("half", kPropertyTypeNumber, 0, 0.5);
                    if (!half.has_range() || half.number_max_value() != 0.5) return 2;
                    if (!gain.set_value(1) || gain.value<double>() != 1.0) return 3;
                    if (gain.set_value(2) || gain.value<double>() != 1.0) return 4;
                    if (!gain.set_value(0.25) || gain.value<double>() != 0.25) return 5;
                    Property integer("count", kPropertyTypeInteger, 0, 10);
                    if (!integer.has_range() || integer.max_value() != 10) return 6;
                    std::cout << "custom\t{\"property_api\":\"ok\"}\n";
                    return 0;
                }
                if (mode == "oversize") {
                    server.AddTool("oversize", std::string(9000, 'x'), PropertyList(),
                        [](const PropertyList&) -> ToolResult { return true; });
                }
                if (mode == "tavily" || mode == "tavily-boot" || mode == "firecrawl" ||
                    mode == "firecrawl-boot" || mode == "searchapi" || mode == "searchapi-boot") {
                    if (mode == "tavily-boot") saved_tavily_key = "tvly-host-test";
                    if (mode == "firecrawl-boot") saved_firecrawl_key = "fc-host-test";
                    if (mode == "searchapi-boot") saved_searchapi_key = "sa-host-test";
                    server.AddCommonTools();
                }
                McpServer::ResponseSender sender;
                if (argc > 1 && std::string(argv[1]) == "custom-sender") {
                    sender = [](const std::string& payload) {
                        std::cout << "custom\t" << payload << '\n';
                    };
                }
                std::string request;
                while (std::getline(std::cin, request)) {
                    if (request == ":set-key" || request == ":clear-key") {
                        if (McpTools::SaveTavilyApiKey(request == ":set-key" ? "tvly-host-test" : "") !=
                            ESP_OK) std::abort();
                    } else if (request == ":set-firecrawl-key" || request == ":clear-firecrawl-key") {
                        if (McpTools::SaveFirecrawlApiKey(
                                request == ":set-firecrawl-key" ? "fc-host-test" : "") != ESP_OK)
                            std::abort();
                    } else if (request == ":set-searchapi-key" ||
                               request == ":clear-searchapi-key") {
                        if (McpTools::SaveSearchApiApiKey(
                                request == ":set-searchapi-key" ? "sa-host-test" : "") != ESP_OK)
                            std::abort();
                    } else {
                        server.ParseMessage(request, sender);
                    }
                    if (mode != "deferred") Application::GetInstance().Drain();
                }
                Application::GetInstance().Drain();
            }
        '''), encoding="utf-8")
        # Allow non-system installations without fetching dependencies in tests.
        cjson_flags = shlex.split(os.environ.get("MCP_CJSON_CFLAGS", "-I/usr/include/cjson"))
        libs = shlex.split(os.environ.get("MCP_CJSON_LIBS", "-lcjson -lmbedcrypto"))
        probe = subprocess.run(
            compiler + ["-std=c++23", *cjson_flags, "-x", "c++", "-", *libs,
                        "-o", str(build / "probe")],
            input="#include <expected>\n#include <cJSON.h>\n#include <mbedtls/base64.h>\n"
                  "int main() { std::expected<int, int> v; cJSON_Delete(cJSON_CreateObject()); "
                  "size_t n; return mbedtls_base64_encode(nullptr, 0, &n, nullptr, 0); }",
            text=True, capture_output=True,
        )
        if probe.returncode:
            raise unittest.SkipTest("requires C++23, cJSON and mbedTLS development headers: "
                                    + probe.stderr)
        cls.executable = build / "mcp_test"
        compiled = subprocess.run(
            compiler + ["-std=c++23", "-fno-exceptions", *cjson_flags,
                        f"-I{build}", f"-I{ROOT / 'main'}",
                        f"-I{ROOT / 'main/boards/common'}",
                        "-include", str(build / "platform.h"), str(driver),
                        str(ROOT / "main/mcp_server.cc"),
                        str(ROOT / "main/mcp_tools.cc"),
                        str(ROOT / "main/boards/common/press_to_talk_mcp_tool.cc"),
                        *libs, "-o", str(cls.executable)],
            capture_output=True, text=True,
        )
        if compiled.returncode:
            raise RuntimeError("MCP host compile failed:\\n" + compiled.stderr)

    def responses(self, requests, custom_sender=True, mode="", expected_count=None):
        process = subprocess.run(
            [str(self.executable), "custom-sender" if custom_sender else "default", mode],
            input="".join((request if isinstance(request, str) else json.dumps(request)) + "\n"
                          for request in requests),
            text=True, encoding="utf-8", capture_output=True, check=True,
        )
        responses = []
        try:
            for line in process.stdout.splitlines():
                route, _, payload = line.partition("\t")
                self.assertEqual(route, "custom" if custom_sender else "default")
                responses.append(json.loads(payload))
        except json.JSONDecodeError as error:
            self.fail(f"MCP response is not valid JSON: {process.stdout!r}: {error}")
        self.assertEqual(len(responses), len(requests) if expected_count is None else expected_count)
        return responses

    @staticmethod
    def call(request_id, name, arguments):
        return {"jsonrpc": "2.0", "id": request_id, "method": "tools/call",
                "params": {"name": name, "arguments": arguments}}

    def assert_error(self, response, request_id, code, message):
        self.assertEqual(response, {"jsonrpc": "2.0", "id": request_id,
                                    "error": {"code": code, "message": message}})

    def test_tool_error_message_round_trips(self):
        for message in ['plain error', 'Invalid mode: "press"', r'path C:\new\file',
                        'first\nsecond\r\n\tline', '\b\f\x01\x1f', '错误：模式无效', '']:
            for custom_sender in [True, False]:
                with self.subTest(message=message, custom_sender=custom_sender):
                    request = self.call(42, "test.error", {"message": message})
                    response, = self.responses([request], custom_sender)
                    self.assert_error(response, 42, -32603, message)

    def test_real_press_to_talk_error_and_subsequent_success(self):
        mode = '"press_to_talk"'
        requests = [self.call(1, "self.set_press_to_talk", {"mode": mode}),
                    self.call(2, "self.set_press_to_talk", {"mode": "press_to_talk"}),
                    self.call(3, "self.set_press_to_talk", {"mode": "click_to_talk"})]
        error, *successes = self.responses(requests)
        self.assert_error(error, 1, -32603, "Invalid mode: " + mode)
        for request_id, response in zip([2, 3], successes):
            self.assertEqual(response, {"jsonrpc": "2.0", "id": request_id,
                "result": {"content": [{"type": "text", "text": "true"}], "isError": False}})

    def test_unknown_method_and_tool_errors(self):
        name = 'unknown"\\\n方法'
        requests = [{"jsonrpc": "2.0", "id": 0, "method": name},
                    self.call(-1, name, {})]
        method, tool = self.responses(requests)
        self.assert_error(method, 0, -32601, "Method not implemented: " + name)
        self.assert_error(tool, -1, -32602, "Unknown tool: " + name)

    def test_missing_argument_keeps_error_code(self):
        response, = self.responses([self.call(7, "self.set_press_to_talk", {})])
        self.assert_error(response, 7, -32602, "Missing required argument: mode")

    def test_tavily_registration_tracks_key(self):
        name = "self.tavily.web_search"

        def search(request_id):
            return self.call(request_id, name, {"query": "sample"})

        responses = self.responses([
            self.modern(1), search(2), ":set-key", self.modern(3),
            search(4), ":clear-key", self.modern(5), search(6),
        ], mode="tavily", expected_count=6)
        by_id = {reply["id"]: reply for reply in responses}
        self.assertNotIn(name, [tool["name"] for tool in by_id[1]["result"]["tools"]])
        self.assert_error(by_id[2], 2, -32602, "Unknown tool: " + name)
        self.assertIn(name, [tool["name"] for tool in by_id[3]["result"]["tools"]])
        self.assertNotIn("tvly-host-test", json.dumps(by_id[3]))
        self.assertEqual(by_id[4]["result"]["content"][0]["text"], "Answer: host Tavily result\n\n")
        self.assertNotIn(name, [tool["name"] for tool in by_id[5]["result"]["tools"]])
        self.assert_error(by_id[6], 6, -32602, "Unknown tool: " + name)

    def test_tavily_is_registered_at_boot_with_a_saved_key(self):
        response, = self.responses([self.modern(1)], mode="tavily-boot")
        names = [tool["name"] for tool in response["result"]["tools"]]
        self.assertIn("self.tavily.web_search", names)
        self.assertNotIn("self.firecrawl.web_search", names)
        self.assertNotIn("self.web_search", names)

    def test_firecrawl_registration_tracks_key(self):
        name = "self.firecrawl.web_search"

        def search(request_id):
            return self.call(request_id, name, {"query": "sample"})

        responses = self.responses([
            self.modern(1), search(2), ":set-firecrawl-key", self.modern(3),
            search(4), ":clear-firecrawl-key", self.modern(5), search(6),
        ], mode="firecrawl", expected_count=6)
        by_id = {reply["id"]: reply for reply in responses}
        self.assertNotIn(name, [tool["name"] for tool in by_id[1]["result"]["tools"]])
        self.assert_error(by_id[2], 2, -32602, "Unknown tool: " + name)
        names = [tool["name"] for tool in by_id[3]["result"]["tools"]]
        self.assertIn(name, names)
        self.assertNotIn("self.tavily.web_search", names)
        self.assertNotIn("fc-host-test", json.dumps(by_id[3]))
        self.assertEqual(by_id[4]["result"]["content"][0]["text"],
                         "1. Host Firecrawl result\n   URL: https://example.com/\n   host snippet\n")
        self.assertNotIn(name, [tool["name"] for tool in by_id[5]["result"]["tools"]])
        self.assert_error(by_id[6], 6, -32602, "Unknown tool: " + name)

    def test_firecrawl_is_registered_at_boot_with_a_saved_key(self):
        response, = self.responses([self.modern(1)], mode="firecrawl-boot")
        names = [tool["name"] for tool in response["result"]["tools"]]
        self.assertIn("self.firecrawl.web_search", names)
        self.assertNotIn("self.tavily.web_search", names)
        self.assertNotIn("self.searchapi.web_search", names)

    def test_searchapi_registration_tracks_key(self):
        name = "self.searchapi.web_search"

        def search(request_id):
            return self.call(request_id, name, {"query": "sample query"})

        responses = self.responses([
            self.modern(1), search(2), ":set-searchapi-key", self.modern(3),
            search(4), ":clear-searchapi-key", self.modern(5), search(6),
        ], mode="searchapi", expected_count=6)
        by_id = {reply["id"]: reply for reply in responses}
        self.assertNotIn(name, [tool["name"] for tool in by_id[1]["result"]["tools"]])
        self.assert_error(by_id[2], 2, -32602, "Unknown tool: " + name)
        names = [tool["name"] for tool in by_id[3]["result"]["tools"]]
        self.assertIn(name, names)
        self.assertNotIn("self.tavily.web_search", names)
        self.assertNotIn("self.firecrawl.web_search", names)
        self.assertNotIn("sa-host-test", json.dumps(by_id[3]))
        self.assertEqual(by_id[4]["result"]["content"][0]["text"],
                         "1. Host SearchApi result\n   URL: https://example.net/\n   host snippet\n")
        self.assertNotIn(name, [tool["name"] for tool in by_id[5]["result"]["tools"]])
        self.assert_error(by_id[6], 6, -32602, "Unknown tool: " + name)

    def test_searchapi_is_registered_at_boot_with_a_saved_key(self):
        response, = self.responses([self.modern(1)], mode="searchapi-boot")
        names = [tool["name"] for tool in response["result"]["tools"]]
        self.assertIn("self.searchapi.web_search", names)
        self.assertNotIn("self.tavily.web_search", names)
        self.assertNotIn("self.firecrawl.web_search", names)

    @staticmethod
    def modern(request_id, method="tools/list", params=None, capabilities=None):
        return {"jsonrpc": "2.0", "id": request_id, "method": method, "params": {
            **(params or {}),
            "_meta": {
                "io.modelcontextprotocol/protocolVersion": "2026-07-28",
                "io.modelcontextprotocol/clientInfo": {"name": "host", "version": "1"},
                "io.modelcontextprotocol/clientCapabilities": capabilities or {},
            },
        }}

    @classmethod
    def photo(cls, request_id, vision=None):
        caps = {} if vision is None else {"extensions": {"me.xiaozhi/vision": vision}}
        return cls.modern(request_id, "tools/call",
                          {"name": "self.camera.take_photo", "arguments": {"question": "look"}},
                          caps)

    @staticmethod
    def legacy_init(url="https://legacy.example/", token="legacy-secret"):
        return {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
            "capabilities": {"vision": {"url": url, "token": token}}}}

    def test_discovery_before_conversation_hello(self):
        request = self.modern(10000, "server/discover")
        response, = self.responses([request])
        result = response["result"]
        self.assertEqual(response["id"], 10000)
        self.assertEqual(result["supportedVersions"], ["2026-07-28", "2024-11-05"])
        self.assertEqual(result["capabilities"],
                         {"tools": {}, "extensions": {"me.xiaozhi/vision": {}}})
        self.assertEqual(result["_meta"]["io.modelcontextprotocol/serverInfo"],
                         {"name": "host-test", "version": "test"})
        self.assertEqual(result["resultType"], "complete")
        self.assertEqual((result["ttlMs"], result["cacheScope"]), (60000, "private"))

    def test_requests_select_their_own_era(self):
        requests = [self.legacy_init(), self.modern("modern-list"),
                    {"jsonrpc": "2.0", "id": 3, "method": "tools/list"},
                    self.modern(4, "tools/call",
                                {"name": "test.integer", "arguments": {"value": 7}})]
        initialize, modern_list, legacy_list, call = self.responses(requests)
        self.assertEqual(initialize["result"]["protocolVersion"], "2024-11-05")
        self.assertNotIn("resultType", initialize["result"])
        self.assertEqual(modern_list["result"]["tools"], legacy_list["result"]["tools"])
        self.assertEqual(modern_list["result"]["resultType"], "complete")
        self.assertNotIn("resultType", legacy_list["result"])
        self.assertNotIn("ttlMs", legacy_list["result"])
        self.assertEqual(call["result"]["content"][0]["text"], "7")

    def test_string_and_safe_integer_ids_round_trip(self):
        ids = ['quote"\\\n标识', "", -9007199254740991, 9007199254740991]
        replies = self.responses([self.modern(i, "tools/call",
                                 {"name": "test.integer", "arguments": {"value": 3}}) for i in ids])
        self.assertEqual([r["id"] for r in replies], ids)
        for reply, original in zip(replies, ids):
            self.assertIs(type(reply["id"]), type(original))

    def test_invalid_ids_do_not_execute_tools(self):
        requests = [self.call(i, "self.camera.take_photo", {"question": "look"})
                    for i in [None, True, {}, [], 1.25, 9007199254740992]]
        replies = self.responses(requests + [self.call(9, "test.captures", {})])
        for response in replies[:-1]:
            self.assertEqual(response["error"]["code"], -32600)
            self.assertNotIn("id", response)
        self.assertEqual(replies[-1]["result"]["content"][0]["text"], "0")

    def test_notifications_do_not_execute_or_reply(self):
        notification = {"jsonrpc": "2.0", "method": "tools/call", "params": {
            "name": "self.camera.take_photo", "arguments": {"question": "look"}}}
        response, = self.responses([{"jsonrpc": "2.0", "method": "notifications/initialized"},
                                   notification, self.call(8, "test.captures", {})], expected_count=1)
        self.assertEqual(response["result"]["content"][0]["text"], "0")

    def test_parse_errors_reject_trailing_data(self):
        valid = json.dumps(self.call(1, "self.camera.take_photo", {"question": "look"}))
        replies = self.responses(["{", valid + " garbage", [], {"jsonrpc": "1.0", "id": 5,
                                  "method": "tools/list"}, self.call(9, "test.captures", {})])
        self.assertEqual([r["error"]["code"] for r in replies[:-1]],
                         [-32700, -32700, -32600, -32600])
        self.assertEqual(replies[-1]["result"]["content"][0]["text"], "0")

    def test_modern_metadata_cannot_fall_back_to_legacy(self):
        key = "io.modelcontextprotocol/"
        cases = [
            {"jsonrpc": "2.0", "id": 1, "method": "server/discover"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {"_meta": []}},
        ]
        for bad_meta in [{key + "protocolVersion": "2026-07-28"},
                         {key + "clientCapabilities": {}},
                         {key + "protocolVersion": 20260728, key + "clientCapabilities": {}},
                         {key + "protocolVersion": "2026-07-28", key + "clientCapabilities": []},
                         {key + "protocolVersion": "2026-07-28",
                          key + "clientCapabilities": {"extensions": []}},
                         {key + "protocolVersion": "2026-07-28", key + "clientCapabilities": {},
                          key + "clientInfo": {"name": 1, "version": "1"}}]:
            cases.append({"jsonrpc": "2.0", "id": 3, "method": "tools/list",
                          "params": {"_meta": bad_meta}})
        for response in self.responses(cases):
            self.assertEqual(response["error"]["code"], -32602)

    def test_unsupported_version_and_modern_initialize(self):
        request = self.modern(11)
        version = 'unknown"\\\nversion'
        request["params"]["_meta"]["io.modelcontextprotocol/protocolVersion"] = version
        mismatch, initialize = self.responses([request, self.modern(12, "initialize")])
        self.assertEqual(mismatch["error"]["code"], -32022)
        self.assertEqual(mismatch["error"]["data"],
                         {"supported": ["2026-07-28", "2024-11-05"], "requested": version})
        self.assertEqual(initialize["error"]["code"], -32601)

    def test_vision_missing_capability_does_not_use_initialize(self):
        _, response, count = self.responses([
            self.legacy_init(), self.photo("no-vision"), self.call(3, "test.captures", {})])
        self.assertEqual(response["error"]["code"], -32021)
        self.assertEqual(response["error"]["data"], {
            "requiredCapabilities": {"extensions": {"me.xiaozhi/vision": {}}}})
        self.assertEqual(count["result"]["content"][0]["text"], "0")

    def test_invalid_vision_has_no_capture_side_effect(self):
        visions = [True, [], {}, {"url": 5}, {"url": ""},
                   {"url": "ftp://a"}, {"url": "wss://a"}, {"url": "https://"},
                   {"url": "http:///a"}, {"url": "http://?a"}, {"url": "http://a b"},
                   {"url": "http://a\nb"}, {"url": "https://a", "token": 7},
                   {"url": "https://a", "token": "secret\r\nHeader: bad"}]
        replies = self.responses([self.photo(i+10, v) for i, v in enumerate(visions)] +
                                 [self.call(99, "test.captures", {})])
        for response in replies[:-1]:
            self.assertEqual(response["error"]["code"], -32602)
            self.assertEqual(response["error"]["message"], "Invalid vision configuration")
        self.assertEqual(replies[-1]["result"]["content"][0]["text"], "0")

    def test_modern_and_legacy_vision_are_isolated(self):
        requests = [self.legacy_init(),
                    self.photo("a", {"url": "https://a.example/", "token": "a-secret"}),
                    self.photo("b", {"url": "https://b.example/"}),
                    self.photo("fail", {"url": "https://fail.example/", "token": "failed-secret"}),
                    self.call(6, "self.camera.take_photo", {"question": "legacy"}),
                    self.photo("after-fail", {"url": "http://local.example/", "token": ""})]
        _, a, b, failure, legacy, after = self.responses(requests)
        self.assertEqual(a["result"]["content"][0]["text"], "https://a.example/|a-secret|look")
        self.assertEqual(b["result"]["content"][0]["text"], "https://b.example/||look")
        self.assertTrue(failure["result"]["isError"])
        self.assertEqual(legacy["result"]["content"][0]["text"],
                         "https://legacy.example/|legacy-secret|legacy")
        self.assertEqual(after["result"]["content"][0]["text"], "http://local.example/||look")
        for response in (a, b, failure, legacy, after):
            self.assertNotIn("vision", response.get("result", {}).get("_meta", {}))

    def test_deferred_calls_own_metadata_and_response_ids(self):
        requests = [self.photo('first"\\id', {"url": "https://first.example/", "token": "first"}),
                    self.photo("second", {"url": "https://second.example/", "token": "second"}),
                    self.legacy_init("https://last-legacy.example/", "legacy-last"),
                    self.call("legacy", "self.camera.take_photo", {"question": "last"})]
        for sender in (True, False):
            replies = {r["id"]: r for r in self.responses(requests, sender, mode="deferred")}
            self.assertEqual(replies['first"\\id']["result"]["content"][0]["text"],
                             "https://first.example/|first|look")
            self.assertEqual(replies["second"]["result"]["content"][0]["text"],
                             "https://second.example/|second|look")
            self.assertEqual(replies["legacy"]["result"]["content"][0]["text"],
                             "https://last-legacy.example/|legacy-last|last")

    def test_tool_execution_failure_keeps_legacy_error_and_modern_result(self):
        error = 'error"\\\nmessage'
        legacy, modern = self.responses([self.call(1, "test.error", {"message": error}),
            self.modern(2, "tools/call", {"name": "test.error", "arguments": {"message": error}})])
        self.assert_error(legacy, 1, -32603, error)
        self.assertEqual(modern["result"]["resultType"], "complete")
        self.assertEqual(modern["result"]["content"], [{"type": "text", "text": error}])
        self.assertTrue(modern["result"]["isError"])

    def test_modern_integer_rejects_fractions(self):
        bad, good = self.responses([
            self.modern(1, "tools/call", {"name": "test.integer", "arguments": {"value": 1.5}}),
            self.modern(2, "tools/call", {"name": "test.integer", "arguments": {"value": 4}})])
        self.assertEqual(bad["error"]["code"], -32602)
        self.assertEqual(good["result"]["content"][0]["text"], "4")

    def test_number_accepts_fractions_within_range(self):
        legacy, integer, default, modern = self.responses([
            self.call(1, "test.number", {"value": 0.295}),
            self.call(2, "test.number", {"value": -1}),
            self.call(3, "test.number", {}),
            self.modern(4, "tools/call", {"name": "test.number", "arguments": {"value": 0.25}})])
        self.assertEqual(legacy["result"]["content"][0]["text"], "0.295")
        self.assertEqual(integer["result"]["content"][0]["text"], "-1")
        self.assertEqual(default["result"]["content"][0]["text"], "0.5")
        self.assertEqual(modern["result"]["content"][0]["text"], "0.25")

    def test_number_rejects_out_of_range_non_finite_and_strings(self):
        above, below, infinite, text = self.responses([
            self.call(1, "test.number", {"value": 1.5}),
            self.call(2, "test.number", {"value": -1.25}),
            # cJSON reads 1e999 as infinity.
            '{"jsonrpc":"2.0","id":3,"method":"tools/call",'
            '"params":{"name":"test.number","arguments":{"value":1e999}}}',
            self.call(4, "test.number", {"value": "0.5"})])
        self.assert_error(above, 1, -32602, "Property 'value': value 1.5 exceeds maximum 1")
        self.assert_error(below, 2, -32602, "Property 'value': value -1.25 is below minimum -1")
        self.assert_error(infinite, 3, -32602, "Property 'value': value must be a finite number")
        self.assert_error(text, 4, -32602, "Invalid type for argument: value")

    def test_number_schema(self):
        listing, = self.responses([self.modern(1)])
        tool, = [t for t in listing["result"]["tools"] if t["name"] == "test.number"]
        self.assertEqual(tool["inputSchema"]["properties"]["value"],
                         {"type": "number", "default": 0.5, "minimum": -1, "maximum": 1})
        self.assertNotIn("value", tool["inputSchema"].get("required", []))

    def test_number_advertised_bounds_are_accepted(self):
        listing, = self.responses([self.modern(1)], mode="numbers")
        tools = {t["name"]: t for t in listing["result"]["tools"]}
        minimum = tools["test.sum_bounds"]["inputSchema"]["properties"]["value"]["minimum"]
        self.assertEqual(minimum, 0.1 + 0.2)
        call, = self.responses([self.call(2, "test.sum_bounds", {"value": minimum})],
                               mode="numbers")
        self.assertNotIn("error", call)
        self.assertEqual(tools["test.mixed"]["inputSchema"]["properties"],
                         {"gain": {"type": "number", "default": 0.5, "minimum": 0, "maximum": 1},
                          "lower": {"type": "number", "minimum": 0, "maximum": 0.5}})

    def test_number_property_api(self):
        result, = self.responses([], mode="property-api", expected_count=1)
        self.assertEqual(result, {"property_api": "ok"})

    def test_modern_image_uses_standard_content_shape(self):
        legacy, modern = self.responses([self.call(1, "test.image", {}),
                                         self.modern(2, "tools/call",
                                                     {"name": "test.image", "arguments": {}})])
        self.assertIsInstance(legacy["result"]["content"][0]["image"], str)
        self.assertEqual(modern["result"]["content"],
                         [{"type": "image", "mimeType": "image/jpeg", "data": "YWJj"}])

    def test_empty_and_user_only_catalogs(self):
        response, discovery = self.responses(
            [self.modern(1), self.modern(2, "server/discover")], mode="empty")
        self.assertEqual(response["result"]["tools"], [])
        self.assertEqual(discovery["result"]["capabilities"], {"tools": {}})
        regular, users = self.responses(
            [self.modern(1), self.modern(2, params={"withUserTools": True})], mode="user-only")
        self.assertEqual(regular["result"]["tools"], [])
        self.assertEqual([t["name"] for t in users["result"]["tools"]], ["test.user"])

    def test_pagination_payload_budget_and_filtering(self):
        tools = []
        cursor = None
        for page in range(20):
            params = {"withUserTools": False}
            if cursor:
                params["cursor"] = cursor
            result, = self.responses([self.modern(page, params=params)], mode="pages")
            self.assertLessEqual(len(json.dumps(result, separators=(",", ":")).encode()), 8000)
            self.assertEqual((result["result"]["ttlMs"], result["result"]["cacheScope"]),
                             (60000, "private"))
            tools.extend(result["result"]["tools"])
            cursor = result["result"].get("nextCursor")
            if not cursor:
                break
        else:
            self.fail("Pagination failed to complete")
        names = [tool["name"] for tool in tools]
        self.assertEqual(len(names), len(set(names)))
        self.assertNotIn("test.user", names)
        self.assertEqual([n for n in names if n.startswith("page.")],
                         ["page." + str(i) for i in range(40)])
        users, = self.responses([self.modern(1, params={"withUserTools": True})])
        self.assertIn("test.user", [t["name"] for t in users["result"]["tools"]])

    def test_invalid_list_params_and_oversize_tool(self):
        for params in [{"cursor": 1}, {"withUserTools": 1}, {"cursor": "unknown"}]:
            response, = self.responses([self.modern(1, params=params)])
            self.assertEqual(response["error"]["code"], -32602)
        response, = self.responses([self.modern(1, params={"cursor": "oversize"})], mode="oversize")
        self.assertEqual(response["error"]["code"], -32603)


if __name__ == "__main__":
    unittest.main()
