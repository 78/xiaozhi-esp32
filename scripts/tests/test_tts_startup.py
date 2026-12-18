"""Exercise the application TTS callbacks with deterministic packet interleavings."""
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def block(text, marker):
    """Extract one braced C++ block without relying on the next declaration."""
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


class TtsStartupTest(unittest.TestCase):
    def test_startup_order_and_cancellation(self):
        cc = (ROOT / 'main/application.cc').read_text(encoding='utf8')
        header = (ROOT / 'main/application.h').read_text(encoding='utf8')
        code = r"""
#include <mutex>
#include <cstdint>
#include <cstring>
#include <string>
#include <memory>
#include <functional>
#include <vector>
#include <deque>
#include <cassert>
#include <cstdio>
#define ESP_LOGI(...) ((void)0)
int warnings=0;
#define ESP_LOGW(...) (++warnings)
#define MAX_DECODE_PACKETS_IN_QUEUE 20
int64_t now_us=1000000;
int64_t esp_timer_get_time(){return now_us;}
struct AudioStreamPacket { int id; };
using Packet=std::unique_ptr<AudioStreamPacket>;
struct cJSON { const char* valuestring; };
bool cJSON_IsString(const cJSON* s){return s && s->valuestring;}
const cJSON* cJSON_GetObjectItem(const cJSON* s, const char* k){
    static const cJSON type{"tts"};
    return strcmp(k,"type")==0 ? &type : s;
}
namespace Lang::Sounds { constexpr int OGG_POPUP=0; }
struct Protocol {
    int listen_requests=0;
    void SendStartListening(int){++listen_requests;}
    std::function<void(Packet)> audio;
    void OnIncomingAudio(std::function<void(Packet)> fn){audio=fn;}
    bool IsAudioChannelOpened(){return false;}
    void CloseAudioChannel(){}
    void send(int n){audio(std::make_unique<AudioStreamPacket>(AudioStreamPacket{n}));}
} proto;
enum { kDeviceStateListening, kDeviceStateSpeaking, kDeviceStateIdle, kDeviceStateNotifying };
enum { kListeningModeAutoStop, kListeningModeManualStop, kListeningModeRealtime };
struct Application {
    std::shared_ptr<Protocol> protocol_{&proto, [](Protocol*){}};
    bool pending_listening_start_=false, play_popup_on_listening_=false;
    void StartListeningAudio();
    void ConfigureWakeWordForListening(){}
    void StopNotification(){}
    void ResetProtocol();
    void listening_event(){ @listening }
    void playback_drained(){ @drained }
    int device_state_=kDeviceStateListening, listening_mode_=0;
    std::deque<std::function<void()>> jobs;
    struct Sink {
        std::vector<int> frames;
        bool mic=true, wake=false;
        std::string events;
        void PlaySound(int){}
        bool IsAudioProcessorRunning(){return mic;}
        bool IsPlaybackIdle(){return frames.empty();}
        bool IsAfeWakeWord(){return true;}
        void EnableVoiceProcessing(bool value){mic=value; events+="mic ";}
        void EnableWakeWordDetection(bool value){wake=value; events+="wake ";}
        void ResetDecoder(){events+="reset ";frames.clear();proto.send(3);}
        void PushPacketToDecodeQueue(Packet p){
            events+="frame ";
            if(frames.size()<MAX_DECODE_PACKETS_IN_QUEUE) frames.push_back(p->id);
        }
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
    void setup(bool use_udp=true){ @audio }
    void json(const char* state_value){
        cJSON message{state_value};
        auto root=&message;
        auto type=cJSON_GetObjectItem(root,"type");
        @json
    }
};
@cancel
@reset
@listen_start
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
    auto& sink=a.audio_service_;
    sink.mic=true; sink.wake=false; sink.events.clear();
    a.json("start"); proto.send(7); a.json("stop"); a.drain();
    assert((q==std::vector<int>{7,2,3}));
    assert(a.device_state_==kDeviceStateListening);
    assert(sink.events=="mic wake reset frame frame frame ");
    assert(!sink.mic && sink.wake);
    a.listening_event();
    assert(a.pending_listening_start_ && !sink.mic);
    q.clear(); a.playback_drained(); a.playback_drained();
    assert(sink.mic && proto.listen_requests==1 && !a.pending_listening_start_);
    a.json("start"); proto.send(8); a.json("stop"); a.drain();
    a.listening_event();
    assert(a.pending_listening_start_ && !sink.mic);
    // Without a close callback the deferred drain must not restart capture.
    a.ResetProtocol(); a.drain();
    q.clear(); a.playback_drained();
    assert(!sink.mic && !a.pending_listening_start_ && proto.listen_requests==1);
    assert(!a.protocol_ && a.device_state_==kDeviceStateIdle);
    a.protocol_={&proto, [](Protocol*){}};
    a.json("start");
    for(int i=0;i<70;i++) proto.send(i);
    assert(a.pending_tts_packets_.size()==MAX_DECODE_PACKETS_IN_QUEUE);
    a.drain();
    assert(warnings==1);
    assert(q.size()==MAX_DECODE_PACKETS_IN_QUEUE);
    for(int i=0;i<MAX_DECODE_PACKETS_IN_QUEUE;++i) assert(q[i]==i);
    a.json("stop"); a.CancelTts(); a.drain();
    assert(a.device_state_==kDeviceStateListening);
    a.json("start"); proto.send(11); a.json("stop");
    a.json("start"); proto.send(12); a.drain();
    assert((q==std::vector<int>{12,2,3}));
    assert(a.device_state_==kDeviceStateSpeaking);
    // The first start has already run. Its queued stop is superseded.
    q.resize(MAX_DECODE_PACKETS_IN_QUEUE, 99);
    a.aborted_=true;
    a.json("stop"); a.json("start"); proto.send(13); a.drain();
    assert((q==std::vector<int>{13,3}));
    assert(!a.aborted_ && a.device_state_==kDeviceStateSpeaking);
    a.listening_mode_=kListeningModeManualStop;
    a.json("stop"); a.drain();
    assert(a.device_state_==kDeviceStateIdle);
    a.listening_mode_=kListeningModeRealtime;
    sink.mic=true; sink.wake=false; sink.events.clear();
    a.json("start"); proto.send(14); a.drain();
    assert(sink.mic && !sink.wake && sink.events=="reset frame frame frame ");
    a.ResetProtocol(); a.json("start"); proto.send(15); a.drain();
    assert(!a.protocol_ && a.pending_tts_packets_.empty());
    assert((q==std::vector<int>{14,2,3}));
    assert(a.device_state_==kDeviceStateIdle);
    a.protocol_={&proto, [](Protocol*){}};
    a.json("start"); a.drain();
    a.ResetProtocol(); a.json("stop"); a.drain();
    assert(!a.protocol_ && a.device_state_==kDeviceStateIdle);
    // MQTT control can lag a whole UDP reply. Do not play before start.
    Application b;
    b.setup();
    auto& frames=b.audio_service_.frames;
    for(int i=10;i<20;++i){proto.send(i); now_us+=60000;}
    assert(frames.empty());
    b.json("start"); b.json("stop"); b.drain();
    assert((frames==std::vector<int>{10,11,12,13,14,15,16,17,18,19,2,3}));
    // Tail packets after stop must not leak into the next reply.
    proto.send(99);
    now_us+=600000;
    proto.send(20); b.json("start"); proto.send(21); b.drain();
    assert((frames==std::vector<int>{20,21,2,3}));
    b.json("stop"); b.drain();
    now_us+=1000000; proto.send(98); now_us+=1500000;
    b.json("start"); b.drain();
    assert((frames==std::vector<int>{2,3}));
    b.json("stop"); b.drain();
    now_us+=1000000; proto.send(97); b.CancelTts(); proto.send(96);
    b.json("start"); b.drain();
    assert((frames==std::vector<int>{2,3}));
    b.json("stop"); b.drain();
    now_us+=1000000; proto.send(95); b.json("start"); b.json("start"); b.drain();
    assert((frames==std::vector<int>{2,3}));
    Application idle;
    idle.setup();
    idle.device_state_=kDeviceStateIdle;
    proto.send(93); idle.json("start"); idle.drain();
    assert((idle.audio_service_.frames==std::vector<int>{2,3}));
    Application orphan;
    orphan.setup();
    proto.send(91); orphan.json("stop"); orphan.drain();
    orphan.json("start"); orphan.drain();
    assert((orphan.audio_service_.frames==std::vector<int>{2,3}));
    Application ws;
    ws.setup(false); proto.send(94); ws.json("start"); ws.drain();
    assert((ws.audio_service_.frames==std::vector<int>{2,3}));
    Application full;
    full.setup();
    for(int i=0;i<70;++i) proto.send(i);
    assert(full.pending_tts_packets_.size()==MAX_DECODE_PACKETS_IN_QUEUE);
    full.json("start"); full.drain();
    for(int i=0;i<MAX_DECODE_PACKETS_IN_QUEUE;++i) assert(full.audio_service_.frames.at(i)==i);
    assert(warnings==2);

}
"""
        # In the original implementation the later state event cleared frames
        # queued after Speaking was published. Simulate that event separately.
        handler = block(cc, 'void Application::HandleStateChangedEvent')
        speaking = handler.split('case kDeviceStateSpeaking:')[1].split('break;')[0]
        code = code.replace('@state_event', 'a.audio_service_.ResetDecoder();'
                            if 'audio_service_.ResetDecoder();' in speaking else '')
        code = code.replace('@listening', block(handler, 'if (play_popup_on_listening_ ||'))
        code = code.replace('@drained', block(cc, 'if (pending_listening_start_ &&'))
        code = code.replace('@members', '\n'.join(
            line for line in header.splitlines()
            if 'tts_' in line or 'void CancelTts();' in line))
        code = code.replace('@audio', block(cc, 'protocol_->OnIncomingAudio(') + ');')
        tts = block(cc, 'if (strcmp(type->valuestring, "tts")')
        start = 'if (strcmp(state->valuestring, "start")'
        stop = 'if (strcmp(state->valuestring, "stop")'
        code = code.replace('@json', tts[tts.index('{') + 1:tts.index(start)] +
                            block(tts, start) + ' else ' + block(tts, stop))
        code = code.replace('@cancel', block(cc, 'void Application::CancelTts()'))
        code = code.replace('@reset', block(cc, 'void Application::ResetProtocol()'))
        code = code.replace('@listen_start', block(cc, 'void Application::StartListeningAudio()'))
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
