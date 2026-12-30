"""Feed binary frames through the production WebSocket receive callback on the host."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


def block(text, marker):
    """Return the braced block that starts at the first '{' after marker."""
    start = text.index('{', text.index(marker))
    depth = 0
    for i in range(start, len(text)):
        depth += (text[i] == '{') - (text[i] == '}')
        if depth == 0:
            return text[start:i + 1]
    raise ValueError(f'Unclosed block: {marker}')


@unittest.skipUnless(shutil.which('c++'), 'requires a host C++ compiler')
class WebsocketAudioTest(unittest.TestCase):
    def test_binary_frame_lengths(self):
        source = (ROOT / 'main/protocols/websocket_protocol.cc').read_text(encoding='utf8')
        header = (ROOT / 'main/protocols/protocol.h').read_text(encoding='utf8')
        structs = ''.join(f'struct {name} {block(header, "struct " + name)}{suffix};\n'
                          for name, suffix in (('AudioStreamPacket', ''),
                                               ('BinaryProtocol2', ' __attribute__((packed))'),
                                               ('BinaryProtocol3', ' __attribute__((packed))')))
        code = r'''
#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#define ESP_LOGE(...) (++errors)
int errors = 0;
struct cJSON { char* valuestring; };
cJSON* cJSON_ParseWithLength(const char*, size_t) { return nullptr; }
cJSON* cJSON_GetObjectItem(const cJSON*, const char*) { return nullptr; }
bool cJSON_IsString(const cJSON*) { return false; }
void cJSON_Delete(cJSON*) {}
@structs
struct Receiver {
    int version_ = 1;
    int server_sample_rate_ = 24000;
    int server_frame_duration_ = 60;
    std::chrono::steady_clock::time_point last_incoming_time_;
    std::function<void(std::unique_ptr<AudioStreamPacket>)> on_incoming_audio_;
    std::function<void(const cJSON*)> on_incoming_json_;
    void ParseServerHello(const cJSON*) {}
    void OnData(const char* data, size_t len, bool binary) @callback
};
using Bytes = std::vector<uint8_t>;
int main() {
    Receiver receiver;
    std::vector<std::unique_ptr<AudioStreamPacket>> packets;
    receiver.on_incoming_audio_ = [&](auto packet) { packets.push_back(std::move(packet)); };
    // An exact-size heap copy lets the sanitizer catch any read past the frame.
    auto feed = [&](int version, const Bytes& frame) {
        packets.clear();
        errors = 0;
        receiver.version_ = version;
        std::unique_ptr<char[]> copy(new char[frame.size()]);
        if (!frame.empty()) memcpy(copy.get(), frame.data(), frame.size());
        receiver.OnData(copy.get(), frame.size(), true);
        assert(packets.size() + errors == 1);
        assert(frame.empty() || memcmp(copy.get(), frame.data(), frame.size()) == 0);
        return packets.empty() ? nullptr : packets[0].get();
    };
    const Bytes v2 = {0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 0, 0, 0, 3, 7, 8, 9};
    const Bytes v3 = {0, 0, 0, 3, 7, 8, 9};
    const Bytes audio = {7, 8, 9};

    auto packet = feed(1, audio);
    assert(packet && packet->payload == audio && packet->timestamp == 0);
    packet = feed(2, v2);
    assert(packet && packet->payload == audio && packet->timestamp == 258);
    assert(packet->sample_rate == 24000 && packet->frame_duration == 60);
    packet = feed(3, v3);
    assert(packet && packet->payload == audio && packet->timestamp == 0);

    // Bytes after the declared payload are still ignored.
    Bytes padded = v3;
    padded.push_back(1);
    packet = feed(3, padded);
    assert(packet && packet->payload == audio);

    // Every truncation, including one inside the header, is rejected.
    for (size_t size = 0; size < v2.size(); ++size) {
        assert(!feed(2, Bytes(v2.begin(), v2.begin() + size)));
    }
    for (size_t size = 0; size < v3.size(); ++size) {
        assert(!feed(3, Bytes(v3.begin(), v3.begin() + size)));
    }
    Bytes huge = v2;
    huge[12] = huge[13] = huge[14] = huge[15] = 0xff;
    assert(!feed(2, huge));

    // A server that sends raw Opus while the device is configured for version 3.
    assert(!feed(3, Bytes{0x58, 0x0b, 0xe4, 0xc1, 0x36, 0xec}));
}
'''.replace('@structs', structs).replace('@callback', block(source, 'websocket_->OnData('))
        with tempfile.TemporaryDirectory() as directory:
            cpp = pathlib.Path(directory) / 'test.cc'
            binary = pathlib.Path(directory) / 'test'
            cpp.write_text(code, encoding='utf8')
            flags = ['-std=c++20', '-Wall', '-Wextra', '-Werror']
            sanitize = ['-fsanitize=address,undefined', '-fno-sanitize-recover']
            probe = subprocess.run(['c++', *sanitize, '-x', 'c++', '-', '-o', str(binary)],
                                   input='int main() {}', capture_output=True, text=True)
            if probe.returncode == 0:
                flags += sanitize
            build = subprocess.run(['c++', *flags, str(cpp), '-o', str(binary)],
                                   capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
