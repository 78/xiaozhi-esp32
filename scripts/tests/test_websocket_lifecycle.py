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
