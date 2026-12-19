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
    void tick(){ @tick }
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
@prune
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

    // A stop queued before the main task runs must invalidate pre-start UDP now.
    Application stale;
    stale.setup();
    proto.send(80); stale.json("stop"); stale.json("start"); stale.drain();
    assert((stale.audio_service_.frames==std::vector<int>{2,3}));

    // Expire individual packets exactly at the age limit, not the entire FIFO.
    for(int delay:{899999,900000,900001}){
        Application edge;
        edge.setup();
        proto.send(41); now_us+=840000; proto.send(42); now_us+=delay-840000;
        edge.json("start"); edge.drain();
        const auto expected=delay<900000 ? std::vector<int>{41,42,2,3} : std::vector<int>{42,2,3};
        assert(edge.audio_service_.frames==expected);
    }
    // A tick must not discard recent frames, or expire confirmed audio
    // when the main task is delayed after start.
    Application ticking;
    ticking.setup();
    proto.send(51); now_us+=840000; proto.send(52); now_us+=60000;
    ticking.tick();
    assert(ticking.pending_tts_packets_.size()==1);
    ticking.json("start"); proto.send(53); now_us+=1000000;
    ticking.tick(); ticking.drain();
    assert((ticking.audio_service_.frames==std::vector<int>{52,53,2,3}));

    Application burst;
    burst.setup();
    for(int i=0;i<30;++i){proto.send(100+i); now_us+=60000;}
    burst.json("start"); burst.drain();
    std::vector<int> recent;
    for(int i=116;i<130;++i) recent.push_back(i);
    recent.insert(recent.end(),{2,3});
    assert(burst.audio_service_.frames==recent);

    // The guard needs a quiet gap. A confirmed start bypasses it immediately.
    for(int gap:{499999,500000,500001}){
        Application guard;
        guard.setup();
        guard.json("stop"); guard.drain();
        now_us+=gap; proto.send(70);
        guard.json("start"); proto.send(71); guard.drain();
        const auto expected=gap<500000 ? std::vector<int>{71,2,3} : std::vector<int>{70,71,2,3};
        assert(guard.audio_service_.frames==expected);
    }
    // A delayed main task must not re-arm a guard that already elapsed.
    Application delayed;
    delayed.setup();
    proto.send(90); delayed.json("stop");
    now_us+=500000; proto.send(91); delayed.drain();
    delayed.json("start"); delayed.drain();
    assert((delayed.audio_service_.frames==std::vector<int>{91,2,3}));

    Application tail;
    tail.setup();
    tail.json("stop"); tail.drain();
    now_us+=450000; proto.send(81);
    now_us+=450000; proto.send(82);
    now_us+=500000; proto.send(83);
    tail.json("start"); tail.drain();
    assert((tail.audio_service_.frames==std::vector<int>{83,2,3}));
    // Expiration releases a slot even when the FIFO was full.
    Application slots;
    slots.setup();
    proto.send(40); now_us+=100000;
    for(int i=1;i<MAX_DECODE_PACKETS_IN_QUEUE;++i) proto.send(40+i);
    now_us+=800000; proto.send(60);
    assert(slots.pending_tts_packets_.size()==MAX_DECODE_PACKETS_IN_QUEUE);
    assert(slots.pending_tts_packets_.front().packet->id==41);
    assert(slots.pending_tts_packets_.back().packet->id==60);
    slots.CancelTts();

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
        tick = block(cc, 'if (bits & MAIN_EVENT_CLOCK_TICK)')
        code = code.replace('@tick', block(tick, 'if (!tts_start_pending_ &&'))
        code = code.replace('@listening', block(handler, 'if (play_popup_on_listening_ ||'))
        code = code.replace('@drained', block(cc, 'if (pending_listening_start_ &&'))
        members = header[header.index('    std::mutex tts_buffer_mutex_'):
                         header.index('    void CancelTts();') + len('    void CancelTts();')]
        code = code.replace('@members', members)
        code = code.replace('@prune', block(cc, 'void Application::PruneTtsLocked('))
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
