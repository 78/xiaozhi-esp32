"""Verify WebsocketProtocol tears down the transport before deleting its event group."""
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


class WebsocketLifecycleTest(unittest.TestCase):
    def test_destructor_resets_websocket_before_deleting_event_group(self):
        cc = (ROOT / 'main/protocols/websocket_protocol.cc').read_text(encoding='utf8')
        dtor = block(cc, 'WebsocketProtocol::~WebsocketProtocol()')
        code = r"""
#include <cassert>
#include <functional>
#include <memory>
#include <vector>
#include <string>

struct EventGroup { bool alive = true; };
using EventGroupHandle_t = EventGroup*;

static std::vector<std::string> g_events;

void vEventGroupDelete(EventGroupHandle_t g) {
    assert(g != nullptr && g->alive);
    g->alive = false;
    g_events.push_back("delete_event_group");
}

struct WebSocket {
    EventGroupHandle_t group;
    explicit WebSocket(EventGroupHandle_t g) : group(g) {}
    ~WebSocket() {
        // Simulates an in-flight receive callback firing while the transport stops.
        assert(group != nullptr && group->alive);
        g_events.push_back("reset_websocket");
    }
};

struct WebsocketProtocol {
    EventGroupHandle_t event_group_handle_ = nullptr;
    std::shared_ptr<WebSocket> websocket_;
    ~WebsocketProtocol();
};

@dtor

int main() {
    EventGroup group;
    {
        WebsocketProtocol proto;
        proto.event_group_handle_ = &group;
        proto.websocket_ = std::make_shared<WebSocket>(&group);
    }
    assert(!group.alive);
    assert(g_events.size() == 2);
    assert(g_events[0] == "reset_websocket");
    assert(g_events[1] == "delete_event_group");

    // Null event group must be safe to destroy.
    {
        WebsocketProtocol proto;
        proto.event_group_handle_ = nullptr;
    }
    return 0;
}
"""
        code = code.replace('@dtor', dtor)
        self.compile_and_run(code)

    def test_handshake_guard_and_disconnect_gating(self):
        cc = (ROOT / 'main/protocols/websocket_protocol.cc').read_text(encoding='utf8')
        h = (ROOT / 'main/protocols/websocket_protocol.h').read_text(encoding='utf8')
        code = r"""
#include <arpa/inet.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#define ESP_LOGI(tag, fmt, ...) ((void)0)
#define ESP_LOGW(tag, fmt, ...) ((void)0)
#define ESP_LOGE(tag, fmt, ...) ((void)0)
#define ESP_LOGD(tag, fmt, ...) ((void)0)
#define OPUS_FRAME_DURATION_MS 60
#define WEBSOCKET_PROTOCOL_SERVER_HELLO_EVENT (1 << 0)

using EventBits_t = uint32_t;
using TickType_t = uint32_t;
using BaseType_t = int;
#define pdTRUE 1
#define pdFALSE 0
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

struct MockEventGroup { EventBits_t bits = 0; };
using EventGroupHandle_t = MockEventGroup*;
using WaitHookFn = std::function<void(EventGroupHandle_t)>;
static WaitHookFn g_wait_hook;

EventGroupHandle_t xEventGroupCreate() { return new MockEventGroup(); }
void vEventGroupDelete(EventGroupHandle_t eg) { delete eg; }
EventBits_t xEventGroupSetBits(EventGroupHandle_t eg, EventBits_t bits) { eg->bits |= bits; return eg->bits; }
EventBits_t xEventGroupClearBits(EventGroupHandle_t eg, EventBits_t bits) {
    EventBits_t prev = eg->bits; eg->bits &= ~bits; return prev;
}
EventBits_t xEventGroupWaitBits(EventGroupHandle_t eg, EventBits_t wait_bits, BaseType_t clear_on_exit, BaseType_t, TickType_t) {
    if ((eg->bits & wait_bits) == 0 && g_wait_hook) {
        g_wait_hook(eg);
    }
    EventBits_t ret = eg->bits;
    if (clear_on_exit && (ret & wait_bits)) eg->bits &= ~wait_bits;
    return ret;
}

struct cJSON {
    enum Type { OBJECT, STRING, NUMBER } type = OBJECT;
    std::string str_val;
    int valueint = 0;
    const char* valuestring = nullptr;
    std::map<std::string, cJSON*> children;
    ~cJSON() { for (auto& kv : children) delete kv.second; }
};
cJSON* cJSON_CreateObject() { return new cJSON(); }
void cJSON_Delete(cJSON* item) { delete item; }
void cJSON_free(void* p) { std::free(p); }
cJSON* cJSON_AddStringToObject(cJSON* o, const char* k, const char* v) {
    auto* c = new cJSON(); c->type = cJSON::STRING; c->str_val = v ? v : ""; c->valuestring = c->str_val.c_str(); o->children[k] = c; return c;
}
cJSON* cJSON_AddNumberToObject(cJSON* o, const char* k, double v) {
    auto* c = new cJSON(); c->type = cJSON::NUMBER; c->valueint = static_cast<int>(v); o->children[k] = c; return c;
}
void cJSON_AddItemToObject(cJSON* o, const char* k, cJSON* item) { o->children[k] = item; }
char* cJSON_PrintUnformatted(const cJSON*) {
    static constexpr const char kHello[] = "{\"type\":\"hello\"}";
    auto* buf = static_cast<char*>(std::malloc(sizeof(kHello)));
    std::memcpy(buf, kHello, sizeof(kHello));
    return buf;
}
cJSON* cJSON_GetObjectItem(const cJSON* o, const char* k) {
    if (!o || o->type != cJSON::OBJECT) return nullptr;
    auto it = o->children.find(k); return it == o->children.end() ? nullptr : it->second;
}
bool cJSON_IsString(const cJSON* i) { return i && i->type == cJSON::STRING; }
bool cJSON_IsObject(const cJSON* i) { return i && i->type == cJSON::OBJECT; }
bool cJSON_IsNumber(const cJSON* i) { return i && i->type == cJSON::NUMBER; }

namespace mini_json {
void ws(const char* s, size_t n, size_t& i) { while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i; }
bool pstr(const char* s, size_t n, size_t& i, std::string& out) {
    ws(s, n, i); if (i >= n || s[i] != '"') return false; ++i; out.clear();
    while (i < n && s[i] != '"') { if (s[i] == '\\' && i + 1 < n) ++i; out.push_back(s[i++]); }
    if (i >= n || s[i] != '"') return false; ++i; return true;
}
cJSON* pobj(const char* s, size_t n, size_t& i) {
    ws(s, n, i); if (i >= n || s[i] != '{') return nullptr; ++i;
    auto* o = cJSON_CreateObject();
    while (i < n) {
        ws(s, n, i); if (i < n && s[i] == '}') { ++i; return o; }
        std::string k; if (!pstr(s, n, i, k)) { delete o; return nullptr; }
        ws(s, n, i); if (i >= n || s[i] != ':') { delete o; return nullptr; } ++i; ws(s, n, i);
        if (i < n && s[i] == '"') { std::string v; if (!pstr(s, n, i, v)) { delete o; return nullptr; } cJSON_AddStringToObject(o, k.c_str(), v.c_str()); }
        else if (i < n && s[i] == '{') { auto* ch = pobj(s, n, i); if (!ch) { delete o; return nullptr; } cJSON_AddItemToObject(o, k.c_str(), ch); }
        else if (i < n && (s[i] == '-' || (s[i] >= '0' && s[i] <= '9'))) {
            int sg = 1; if (s[i] == '-') { sg = -1; ++i; }
            int num = 0; while (i < n && s[i] >= '0' && s[i] <= '9') num = num * 10 + (s[i++] - '0');
            cJSON_AddNumberToObject(o, k.c_str(), sg * num);
        } else { delete o; return nullptr; }
        ws(s, n, i); if (i < n && s[i] == ',') ++i;
    }
    delete o; return nullptr;
}
}
cJSON* cJSON_ParseWithLength(const char* d, size_t n) { size_t i = 0; return mini_json::pobj(d, n, i); }

struct NetworkError { std::string msg = "err"; std::string ToString() const { return msg; } };
namespace Lang::Strings {
inline constexpr const char* SERVER_ERROR = "SERVER_ERROR";
inline constexpr const char* SERVER_NOT_CONNECTED = "SERVER_NOT_CONNECTED";
inline constexpr const char* SERVER_TIMEOUT = "SERVER_TIMEOUT";
}

struct WebSocket {
    bool connected_ = false;
    bool fail_send_ = false;
    std::function<void(const char*, size_t, bool)> on_data_;
    std::function<void(const char*, size_t)> on_ping_;
    std::function<void()> on_disconnected_;
    ~WebSocket() {
        // Matches esp-ml307: destroying a connected transport fires OnDisconnected.
        if (connected_ && on_disconnected_) {
            connected_ = false;
            on_disconnected_();
        }
    }
    bool IsConnected() const { return connected_; }
    void SetHeader(const char*, const char*) {}
    void OnData(std::function<void(const char*, size_t, bool)> cb) { on_data_ = std::move(cb); }
    void OnPing(std::function<void(const char*, size_t)> cb) { on_ping_ = std::move(cb); }
    void OnDisconnected(std::function<void()> cb) { on_disconnected_ = std::move(cb); }
    std::expected<void, NetworkError> Connect(const char*) { connected_ = true; return {}; }
    bool Send(const std::string&) { return !fail_send_; }
    bool Send(const void*, size_t, bool) { return !fail_send_; }
    void SendPong(const char*, size_t) {}
    void DeliverText(const std::string& json) { if (on_data_) on_data_(json.data(), json.size(), false); }
    void DropConnection() {
        if (connected_) {
            connected_ = false;
            if (on_disconnected_) on_disconnected_();
        }
    }
};

struct AudioStreamPacket { int sample_rate = 16000; int frame_duration = 60; uint32_t timestamp = 0; std::vector<uint8_t> payload; };
struct BinaryProtocol2 { uint16_t version; uint16_t type; uint32_t reserved; uint32_t timestamp; uint32_t payload_size; uint8_t payload[]; } __attribute__((packed));
struct BinaryProtocol3 { uint8_t type; uint8_t reserved; uint16_t payload_size; uint8_t payload[]; } __attribute__((packed));

struct Network {
    std::vector<std::weak_ptr<WebSocket>> created_;
    bool next_fail_send_ = false;
    std::shared_ptr<WebSocket> CreateWebSocket(int) {
        auto ws = std::make_shared<WebSocket>();
        ws->fail_send_ = next_fail_send_;
        next_fail_send_ = false;
        created_.push_back(ws);
        return ws;
    }
};
struct Board {
    Network net_;
    static Board& GetInstance() { static Board b; return b; }
    Network* GetNetwork() { return &net_; }
    std::string GetUuid() const { return "uuid"; }
};
struct Settings { Settings(const std::string&, bool) {} std::string GetString(const std::string& k) { return k == "url" ? "ws://test/ws" : ""; } int GetInt(const std::string&) { return 1; } };
struct SystemInfo { static std::string GetMacAddress() { return "00:11:22:33:44:55"; } };
struct Application { static Application& GetInstance() { static Application a; return a; } void Schedule(std::function<void()> fn) { fn(); } };

class Protocol {
public:
    virtual ~Protocol() = default;
    virtual bool Start() = 0;
    virtual bool SendAudio(std::unique_ptr<AudioStreamPacket>) = 0;
    virtual bool OpenAudioChannel() = 0;
    virtual void CloseAudioChannel(bool = true) = 0;
    virtual bool IsAudioChannelOpened() const = 0;
    std::string session_id() const { return session_id_; }
    int server_sample_rate() const { return server_sample_rate_; }
    void OnAudioChannelOpened(std::function<void()> cb) { on_audio_channel_opened_ = std::move(cb); }
    void OnAudioChannelClosed(std::function<void()> cb) { on_audio_channel_closed_ = std::move(cb); }
protected:
    std::function<void(const cJSON*)> on_incoming_json_;
    std::function<void(std::unique_ptr<AudioStreamPacket>)> on_incoming_audio_;
    std::function<void()> on_audio_channel_opened_;
    std::function<void()> on_audio_channel_closed_;
    int server_sample_rate_ = 24000;
    int server_frame_duration_ = 60;
    bool error_occurred_ = false;
    std::string session_id_;
    std::chrono::time_point<std::chrono::steady_clock> last_incoming_time_;
    virtual bool SendText(const std::string&) = 0;
    void SetError(const std::string&, const std::string& = "") { error_occurred_ = true; }
    bool IsTimeout() const { return false; }
    static void AddClientCapabilities(cJSON*, bool = true) {}
};

class WebsocketProtocol : public Protocol {
public:
    WebsocketProtocol();
    ~WebsocketProtocol();
    bool Start() override;
    bool SendAudio(std::unique_ptr<AudioStreamPacket> packet) override;
    bool OpenAudioChannel() override;
    void CloseAudioChannel(bool send_goodbye = true) override;
    bool IsAudioChannelOpened() const override;
private:
    EventGroupHandle_t event_group_handle_;
    std::shared_ptr<WebSocket> websocket_;
    int version_ = 1;
    std::atomic<bool> awaiting_hello_{false};
    std::atomic<bool> channel_opened_{false};
    void ParseServerHello(const cJSON* root);
    bool SendText(const std::string& text) override;
    std::string GetHelloMessage();
};

@ctor
@dtor
@close
@open
@hello
@parse
bool WebsocketProtocol::Start() { return true; }
bool WebsocketProtocol::SendAudio(std::unique_ptr<AudioStreamPacket>) { return true; }
bool WebsocketProtocol::IsAudioChannelOpened() const { return websocket_ != nullptr && websocket_->IsConnected() && !error_occurred_; }
bool WebsocketProtocol::SendText(const std::string& text) {
    if (websocket_ == nullptr || !websocket_->IsConnected()) return false;
    if (!websocket_->Send(text)) { SetError(Lang::Strings::SERVER_ERROR); return false; }
    return true;
}

int main() {
    auto& net = *Board::GetInstance().GetNetwork();

    // 1. Timeout must close socket without firing on_audio_channel_closed_, and next open without hello must fail.
    {
        WebsocketProtocol proto;
        int opened = 0, closed = 0;
        proto.OnAudioChannelOpened([&]() { ++opened; });
        proto.OnAudioChannelClosed([&]() { ++closed; });
        g_wait_hook = nullptr;
        size_t idx = net.created_.size();
        assert(!proto.OpenAudioChannel());
        assert(opened == 0 && closed == 0);
        assert(net.created_[idx].expired());
        assert(!proto.OpenAudioChannel());
        assert(opened == 0 && closed == 0);
    }

    // 2. SendText failure after Connect must not fire on_audio_channel_closed_.
    {
        WebsocketProtocol proto;
        int closed = 0;
        proto.OnAudioChannelClosed([&]() { ++closed; });
        net.next_fail_send_ = true;
        assert(!proto.OpenAudioChannel());
        assert(closed == 0);
    }

    // 3. Duplicate hello during open session must not mutate session_id_ or leak across CloseAudioChannel().
    {
        WebsocketProtocol proto;
        int opened = 0, closed = 0;
        proto.OnAudioChannelOpened([&]() { ++opened; });
        proto.OnAudioChannelClosed([&]() { ++closed; });
        g_wait_hook = [&](EventGroupHandle_t) {
            if (auto ws = net.created_.back().lock()) {
                ws->DeliverText("{\"type\":\"hello\",\"transport\":\"udp\",\"session_id\":\"bad\"}");
                ws->DeliverText("{\"type\":\"hello\",\"transport\":\"websocket\",\"session_id\":\"s1\",\"audio_params\":{\"sample_rate\":16000,\"frame_duration\":60}}");
            }
        };
        assert(proto.OpenAudioChannel());
        assert(opened == 1 && closed == 0 && proto.session_id() == "s1" && proto.server_sample_rate() == 16000);
        if (auto ws = net.created_.back().lock()) {
            ws->DeliverText("{\"type\":\"hello\",\"transport\":\"websocket\",\"session_id\":\"dup\",\"audio_params\":{\"sample_rate\":8000}}");
        }
        assert(proto.session_id() == "s1" && proto.server_sample_rate() == 16000);
        proto.CloseAudioChannel();
        assert(closed == 1);

        g_wait_hook = nullptr;
        assert(!proto.OpenAudioChannel());
        assert(opened == 1 && closed == 1);
    }

    // 4. Replacing a still-connected socket in OpenAudioChannel must not fire on_audio_channel_closed_.
    {
        WebsocketProtocol proto;
        int opened = 0, closed = 0;
        proto.OnAudioChannelOpened([&]() { ++opened; });
        proto.OnAudioChannelClosed([&]() { ++closed; });
        g_wait_hook = [&](EventGroupHandle_t) {
            if (auto ws = net.created_.back().lock()) {
                ws->DeliverText("{\"type\":\"hello\",\"transport\":\"websocket\",\"session_id\":\"s1\"}");
            }
        };
        assert(proto.OpenAudioChannel());
        assert(opened == 1 && closed == 0);
        g_wait_hook = [&](EventGroupHandle_t) {
            if (auto ws = net.created_.back().lock()) {
                ws->DeliverText("{\"type\":\"hello\",\"transport\":\"websocket\",\"session_id\":\"s2\"}");
            }
        };
        assert(proto.OpenAudioChannel());
        assert(opened == 2 && closed == 0 && proto.session_id() == "s2");
    }

    // 5. Disconnect racing right after hello is reported exactly once and returns false.
    {
        WebsocketProtocol proto;
        int opened = 0, closed = 0;
        proto.OnAudioChannelOpened([&]() {
            ++opened;
            if (auto ws = net.created_.back().lock()) ws->DropConnection();
        });
        proto.OnAudioChannelClosed([&]() { ++closed; });
        g_wait_hook = [&](EventGroupHandle_t) {
            if (auto ws = net.created_.back().lock()) {
                ws->DeliverText("{\"type\":\"hello\",\"transport\":\"websocket\",\"session_id\":\"s-race\"}");
            }
        };
        assert(!proto.OpenAudioChannel());
        assert(opened == 1 && closed == 1);
        assert(net.created_.back().expired());
        proto.CloseAudioChannel();
        assert(closed == 1);
    }

    return 0;
}
"""
        self.assertIn('channel_opened_', h)
        code = (
            code.replace('@ctor', block(cc, 'WebsocketProtocol::WebsocketProtocol()'))
            .replace('@dtor', block(cc, 'WebsocketProtocol::~WebsocketProtocol()'))
            .replace('@close', block(cc, 'void WebsocketProtocol::CloseAudioChannel(bool send_goodbye)'))
            .replace('@open', block(cc, 'bool WebsocketProtocol::OpenAudioChannel()'))
            .replace('@hello', block(cc, 'std::string WebsocketProtocol::GetHelloMessage()'))
            .replace('@parse', block(cc, 'void WebsocketProtocol::ParseServerHello(const cJSON* root)'))
        )
        self.compile_and_run_cpp23(code)

    def compile_and_run_cpp23(self, code):
        if not shutil.which('c++') and not importlib.util.find_spec('ziglang'):
            self.skipTest('requires c++ or ziglang')
        compiler = [shutil.which('c++')] if shutil.which('c++') else [sys.executable, '-m', 'ziglang', 'c++']
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory) / 'test.cc'
            exe = src.with_suffix('.exe')
            src.write_text(code, encoding='utf8')
            subprocess.run([*compiler, '-std=c++23', str(src), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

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
