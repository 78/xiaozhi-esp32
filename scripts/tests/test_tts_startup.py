"""Exercise the application TTS callbacks with deterministic packet interleavings."""
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def between(text, start, end):
    pos = text.index(start)
    return text[pos:text.index(end, pos)]


class TtsStartupTest(unittest.TestCase):
    def test_startup_order_and_cancellation(self):
        cc = (ROOT / 'main/application.cc').read_text(encoding='utf8')
        header = (ROOT / 'main/application.h').read_text(encoding='utf8')
        code = r"""
#include <mutex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <functional>
#include <vector>
#include <deque>
#include <cassert>
#include <cstdio>
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define MAX_DECODE_PACKETS_IN_QUEUE 40
struct AudioStreamPacket { int id; };
using Packet=std::unique_ptr<AudioStreamPacket>;
struct cJSON { const char* valuestring; };
bool cJSON_IsString(const cJSON* s){return s && s->valuestring;}
const cJSON* cJSON_GetObjectItem(const cJSON* s, const char* k){
    static const cJSON type{"tts"};
    return strcmp(k,"type")==0 ? &type : s;
}
struct Protocol {
    std::function<void(Packet)> audio;
    void OnIncomingAudio(std::function<void(Packet)> fn){audio=fn;}
    void send(int n){audio(std::make_unique<AudioStreamPacket>(AudioStreamPacket{n}));}
} proto;
enum { kDeviceStateListening, kDeviceStateSpeaking, kDeviceStateIdle, kListeningModeManualStop };
struct Application {
    Protocol *protocol_=&proto;
    int device_state_=kDeviceStateListening, listening_mode_=0;
    std::deque<std::function<void()>> jobs;
    struct Sink {
        std::vector<int> frames;
        void ResetDecoder(){frames.clear();proto.send(3);}
        void PushPacketToDecodeQueue(Packet p){frames.push_back(p->id);}
    } audio_service_;
    void Schedule(std::function<void()> fn){jobs.push_back(fn);}
    void drain(){while(!jobs.empty()){auto f=jobs.front(); jobs.pop_front(); f();}}
    bool aborted_=false;
    int GetDeviceState(){return device_state_;}
    bool SetDeviceState(int s){
        device_state_=s;
        if(s==kDeviceStateSpeaking){
            proto.send(2); // after state publication, before decoder reset
        }
        return true;
    }
    @members
    void setup(){ @audio }
    void json(const char* state_value){
        cJSON message{state_value};
        auto root=&message;
        auto type=cJSON_GetObjectItem(root,"type");
        @json
        }}
    }
};
@cancel
int main(){
    Application a;
    a.setup();
    auto& q=a.audio_service_.frames;
    a.json("start"); proto.send(1); a.drain();
    @state_event
    proto.send(4);
    assert((q==std::vector<int>{1,2,3,4}));
    a.json("stop"); a.drain(); proto.send(5); assert(q.size()==4);
    a.json(nullptr); a.drain();
    a.json("start"); proto.send(8); a.CancelTts(); a.drain();
    assert(a.device_state_==kDeviceStateListening && q.size()==4);
    a.json("start"); proto.send(9); a.json("start"); proto.send(1); a.drain();
    assert((q==std::vector<int>{1,2,3}));
    a.CancelTts(); proto.send(6); assert(q.size()==3);
    a.json("stop"); a.drain();
    assert(a.device_state_==kDeviceStateListening);
    a.json("start"); proto.send(7); a.json("stop"); a.drain();
    assert((q==std::vector<int>{7,2,3}));
    assert(a.device_state_==kDeviceStateListening);
    a.json("start");
    for(int i=0;i<70;i++) proto.send(i);
    assert(a.pending_tts_packets_.size()==MAX_DECODE_PACKETS_IN_QUEUE);
    a.drain();
    assert(q.size()==MAX_DECODE_PACKETS_IN_QUEUE);
    for(int i=0;i<MAX_DECODE_PACKETS_IN_QUEUE;++i) assert(q[i]==i);
    a.json("stop"); a.CancelTts(); a.drain();
    assert(a.device_state_==kDeviceStateListening);
    a.json("start"); proto.send(11); a.json("stop");
    a.json("start"); proto.send(12); a.drain();
    assert((q==std::vector<int>{12,2,3}));
    assert(a.device_state_==kDeviceStateSpeaking);
    a.listening_mode_=kListeningModeManualStop;
    a.json("stop"); a.drain();
    assert(a.device_state_==kDeviceStateIdle);
}
"""
        # In the original implementation the later state event cleared frames
        # queued after Speaking was published. Simulate that event separately.
        speaking = between(cc[cc.index('void Application::HandleStateChangedEvent'):],
                           'case kDeviceStateSpeaking:', 'case kDeviceStateNotifying:')
        code = code.replace('@state_event', 'a.audio_service_.ResetDecoder();'
                            if 'audio_service_.ResetDecoder();' in speaking else '')
        code = code.replace('@members', between(
            header, 'std::mutex tts_buffer_mutex_', 'int clock_ticks_'))
        code = code.replace('@audio', between(cc, 'protocol_->OnIncomingAudio(', 'protocol_->OnAudioChannelOpened'))
        code = code.replace('@json', between(cc[cc.index('protocol_->OnIncomingJson'):],
            'if (strcmp(type->valuestring, "tts")', '} else if (strcmp(state->valuestring, "sentence_start")'))
        code = code.replace('@cancel', between(cc, 'void Application::CancelTts()', 'void Application::AbortSpeaking'))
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
