#include "sd_audio_player.h"

#include <algorithm>
#include <cstdio>
#include <new>

#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>

#include "audio_output.h"

namespace {
    constexpr const char* TAG           = "SdAudio";
    constexpr size_t      kReadChunk    = 2048;
    constexpr int         kTaskStack    = 8192;
    constexpr UBaseType_t kTaskPriority = 4;
    constexpr int kWaitDialogEndTicks = 1200;   // 等云端把本轮的话说完 60s
    constexpr int kDialogGraceTicks = 30;       // TTS 还没下发时的宽限期，1.5s
    constexpr int kWaitIdleTicks = 40;          // 主动 StopListening 之后等状态机回到 Idle 40 × 50ms = 2s
    constexpr int64_t kDuckHoldUs = 1500 * 1000;// 唤醒让路的保护窗口
    constexpr int kQuietTicksToLeaveListening = 160;  // 8s
}  // namespace

SdAudioPlayer::SdAudioPlayer() = default;

SdAudioPlayer::~SdAudioPlayer() 
{
    Stop();
}

bool SdAudioPlayer::Init(AudioCodec* codec, SdCard* card) 
{
    if (codec == nullptr || card == nullptr) {
        ESP_LOGE(TAG, "codec/TF 卡为空，无法初始化");
        return false;
    }
    if (ready_) {
        return true;
    }

    card_ = card;

    sink_ = std::make_unique<CodecAudioSink>(codec, [this]() {
        if (active_hook_) {
            active_hook_();
        }
    });

    StreamPlayer::Config cfg;
    cfg.sink          = sink_.get();
    cfg.input_ring_kb = 16;
    cfg.pcm_buf_kb    = 8;
    cfg.pump_slice_ms = 20;
    // codec 的时钟是定死的，播放器必须向它靠：由组件内部重采样
    cfg.output_format = {
        .sample_rate     = static_cast<uint32_t>(codec->output_sample_rate()),
        .bits_per_sample = 16,
        .channels        = static_cast<uint8_t>(codec->output_channels()),
    };

    if (player_.Init(cfg) != ESP_OK) {
        ESP_LOGE(TAG, "播放器初始化失败");
        sink_.reset();
        return false;
    }

    player_.SetVolume(volume_.load());
    player_.OnError([](esp_err_t err, const char* msg) {
        ESP_LOGE(TAG, "播放错误: %s (0x%X)", msg ? msg : "unknown", static_cast<unsigned>(err));
    });
    player_.OnState([](StreamPlayer::State state) {
        ESP_LOGD(TAG, "状态切换: %d", static_cast<int>(state));
    });

    ready_ = true;
    ESP_LOGI(TAG, "初始化完成，输出 %u Hz / %u ch",
             static_cast<unsigned>(cfg.output_format.sample_rate), cfg.output_format.channels);
    return true;
}

bool SdAudioPlayer::PlayFile(const std::string& path) 
{
    return PlayQueue({path}, false, false);
}

bool SdAudioPlayer::PlayQueue(std::vector<std::string> files, bool loop, bool append, bool shuffle) 
{
    if (!ready_ || files.empty()) {
        return false;
    }

    // 模型一次可能连发多个 tool_call，两条会话切换必须串行，否则会同时起两个任务
    std::lock_guard<std::mutex> session_lock(session_mutex_);

    // 替换模式：**无条件**复位上一轮。
    // 旧代码写的是 `if (playing_.load() && !append) Stop();`，但 playing_ 为假并不
    // 等于干净：播放任务刚退出、sink 还开着（kEos 时刻意不关以便连播）、
    // 暂停/让路/等播报标志都还留着。再点一首新歌时这些都算旧状态，必须清掉。
    if (!append) {
        ResetSession();
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (!playing_.load()) {
            queue_.clear();
            queue_index_ = 0;
        }
        queue_.insert(queue_.end(), files.begin(), files.end());
        loop_    = loop;
        shuffle_ = shuffle;
    }

    if (playing_.load()) {
        ESP_LOGI(TAG, "已追加 %u 首到播放队列", static_cast<unsigned>(files.size()));
        return true;
    }

    stop_req_.store(false);
    paused_.store(false);
    user_pause_.store(false);
    // 工具是在云端说话期间被调用的，这一轮还没结束，开播后要负责把它收尾
    leave_dialog_pending_ = IsDialogActive();
    playing_.store(true);

    TaskHandle_t handle = nullptr;
    if (xTaskCreate(TaskEntry, "sd_audio", kTaskStack, this, kTaskPriority, &handle) != pdPASS) {
        ESP_LOGE(TAG, "创建播放任务失败");
        playing_.store(false);
        ClearQueue();
        return false;
    }
    task_.store(handle);
    size_t total = 0;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        total = queue_.size();
    }
    ESP_LOGI(TAG, "开始播放，队列共 %u 首", static_cast<unsigned>(total));
    return true;
}

void SdAudioPlayer::Stop() 
{
    std::lock_guard<std::mutex> lock(session_mutex_);
    ResetSession();
}

void SdAudioPlayer::ResetSession() 
{
    // 1) 请播放任务自己退出：内层循环每 ~50ms 检查一次，暂停中同样会检查
    stop_req_.store(true);

    for (int i = 0; i < 300 && task_.load() != nullptr; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TaskHandle_t handle = task_.load();
    if (handle != nullptr) {
        ESP_LOGW(TAG, "播放任务未在 3 秒内退出，强制删除");
        vTaskDelete(handle);
        // 任务被强杀时 TaskLoop 里的 RAII 不会执行，这里补一次恢复
        if (playback_state_) {
            playback_state_(false);
        }
    }

    // 2) 关输出设备。组件为了无缝连播，kEos 之后 sink 是开着的，
    //    不复位就直接 Start 会让上一段残留的数据先出声
    player_.Stop();

    ClearQueue();
    task_.store(nullptr);
    stop_req_.store(false);
    playing_.store(false);
    paused_.store(false);
    user_pause_.store(false);
    ducked_.store(false);
    // 上一轮"等它播报完再开播"的标志不能留给下一轮，否则新会话会一直等下去
    leave_dialog_pending_ = false;
    AudioOutput::GetInstance().SetLocalGain(1.0f);
    ESP_LOGI(TAG, "播放会话已复位");
}

void SdAudioPlayer::Pause() 
{
    user_pause_.store(true);
    // 立刻生效，避免最长 50ms 的延迟；真正的状态同步仍在播放循环里
    ApplyPause(true);
}

void SdAudioPlayer::Resume() 
{
    user_pause_.store(false);
    if (!(ai_speaking_ && ai_speaking_())) {
        ApplyPause(false);
    }
}

void SdAudioPlayer::SetVolume(uint8_t percent) 
{
    const uint8_t value = percent > 100 ? 100 : percent;
    volume_.store(value);
    player_.SetVolume(value);
}

std::string SdAudioPlayer::CurrentFile() const 
{
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return current_;
}

size_t SdAudioPlayer::QueueSize() const 
{
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return queue_.size() > queue_index_ ? queue_.size() - queue_index_ : 0;
}

void SdAudioPlayer::ClearQueue() 
{
    std::lock_guard<std::mutex> lock(queue_mutex_);
    queue_.clear();
    queue_index_ = 0;
    loop_        = false;
    shuffle_     = false;
    current_.clear();
}

void SdAudioPlayer::ApplyPause(bool want) 
{
    if (want == paused_.load()) {
        return;
    }
    if (want) {
        if (player_.Pause() == ESP_OK) {
            paused_.store(true);
        }
    } else {
        if (player_.Resume() == ESP_OK) {
            paused_.store(false);
        }
    }
}

bool SdAudioPlayer::IsDialogActive() const 
{
    return (ai_speaking_ && ai_speaking_()) || (listening_ && listening_());
}

void SdAudioPlayer::SetDucked(bool ducked) 
{
    duck_since_us_.store(esp_timer_get_time());
    ducked_.store(ducked);
    if (ducked) {
        // 用户主动打断 = 这一轮对话由用户发起，不需要再"等播报结束再开播"。
        // 留着这个标志，播放循环会在暂停期间再调一次 StopListening，
        // 把用户正在进行的聆听掐掉（表现为刚说话就被踢回待命）。
        leave_dialog_pending_.store(false);
    }
}

void SdAudioPlayer::TaskEntry(void* arg) 
{
    static_cast<SdAudioPlayer*>(arg)->TaskLoop();
    vTaskDelete(nullptr);
}

bool SdAudioPlayer::WaitForDialogEnd() 
{
    if (!leave_dialog_pending_) {
        return true;
    }

    // 工具调用可能发生在「聆听中」而不是「说话中」，此时云端还没来得及下发
    // 「好的，正在播放」。先给 1.5s 宽限，等 TTS 到达（状态转 Speaking），
    // 免得刚开播就把这一轮对话掐断。
    for (int i = 0; i < kDialogGraceTicks && !stop_req_.load(); ++i) {
        if (!(listening_ && listening_())) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    if (!stop_req_.load() && ai_speaking_ && ai_speaking_()) {
        ESP_LOGI(TAG, "本轮对话未结束，等待播报完成");
        for (int i = 0; i < kWaitDialogEndTicks && !stop_req_.load(); ++i) {
            if (!ai_speaking_()) {
                break;
            }
            if (listening_ && listening_()) {
                break;  // TTS 已结束，停在聆听态
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    if (stop_req_.load()) {
        return false;
    }

    // 已经回到空闲，说明这一轮自然结束了，不需要再收尾，
    // 也避免把这个标志留到后面误伤用户主动发起的聆听
    if (!IsDialogActive()) {
        leave_dialog_pending_ = false;
        return true;
    }

    // tts.stop 之后应用会切到 Listening（AutoStop 模式的默认行为），
    // 而「AI 优先」要求非空闲就暂停——不主动退出的话音乐会永远不响
    if (listening_ && listening_() && leave_listening_) {
        ESP_LOGI(TAG, "主动结束本轮聆听，开始本地播放");
        leave_dialog_pending_ = false;
        leave_listening_();
        for (int i = 0; i < kWaitIdleTicks && !stop_req_.load() && listening_(); ++i) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }

    return !stop_req_.load();
}

bool SdAudioPlayer::TakeNext(std::string& out) 
{
    std::lock_guard<std::mutex> lock(queue_mutex_);
    if (queue_index_ >= queue_.size()) {
        if (!loop_ || queue_.empty()) {
            return false;
        }
        queue_index_ = 0;
        // 循环时重新洗牌：否则 loop + shuffle 实际是「固定顺序无限循环」，
        // 用户听到第二遍就会发现顺序和第一遍一模一样
        if (shuffle_ && queue_.size() > 1) {
            for (size_t i = queue_.size(); i > 1; --i) {
                const size_t j = static_cast<size_t>(esp_random()) % i;
                std::swap(queue_[i - 1], queue_[j]);
            }
        }
    }
    out      = queue_[queue_index_++];
    current_ = out;
    return true;
}

void SdAudioPlayer::TaskLoop() 
{
    if (!WaitForDialogEnd()) {
        ESP_LOGI(TAG, "播放已取消");
        paused_.store(false);
        ducked_.store(false);
        AudioOutput::GetInstance().SetLocalGain(1.0f);
        playing_.store(false);
        task_.store(nullptr);
        return;
    }

    // 播放会话期间一直挂起唤醒词检测，避免扬声器串音被当成对话输入；
    struct PlaybackStateGuard {
        SdAudioPlayer* self;
        explicit PlaybackStateGuard(SdAudioPlayer* s) : self(s) {
            if (self->playback_state_) {
                self->playback_state_(true);
            }
        }
        ~PlaybackStateGuard() {
            if (self->playback_state_) {
                self->playback_state_(false);
            }
        }
    } playback_state_guard(this);

    std::string path;
    while (!stop_req_.load() && TakeNext(path)) {
        PlayOne(path);
    }

    player_.Stop();
    paused_.store(false);
    // 正常收尾：清掉唤醒让路锁存并恢复增益，下一次播放从满音量开始
    ducked_.store(false);
    AudioOutput::GetInstance().SetLocalGain(1.0f);
    playing_.store(false);
    task_.store(nullptr);
    ESP_LOGI(TAG, "播放队列结束");
}

void SdAudioPlayer::PlayOne(const std::string& path) 
{
    // 走 SdCard 的打开接口：路径归一化、挂载检查、失败日志都在那里，别绕过它用 fopen
    FILE* file = card_->Open(path, "rb");
    if (file == nullptr) {
        ESP_LOGE(TAG, "打开文件失败: %s", path.c_str());
        return;
    }

    if (player_.Start(StreamType::kAuto) != ESP_OK) {
        ESP_LOGE(TAG, "启动解码失败: %s", path.c_str());
        card_->Close(file);
        return;
    }

    // 读缓冲放堆上：IDF 的 -Werror=frame-larger-than=1536 会把 2KB 栈数组判为错误
    std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[kReadChunk]);
    if (buf == nullptr) {
        ESP_LOGE(TAG, "读缓冲分配失败");
        player_.Stop();
        card_->Close(file);
        return;
    }

    ESP_LOGI(TAG, "开始播放: %s", path.c_str());

    quiet_ticks_ = 0;

    size_t pending = 0;
    size_t offset  = 0;
    bool   eos     = false;

    while (!stop_req_.load()) {
        // 1) AI 优先：说话/聆听时让出 I2S，回到空闲后自动继续。
        //    唤醒词触发的那一刻会用 ducked_ 抢先把这里拉成暂停，不用等状态机切到 Listening，
        //    这样误唤醒的代价被压到「歌顿一下」。
        if (ducked_.load() && !(ai_speaking_ && ai_speaking_()) &&
            (esp_timer_get_time() - duck_since_us_.load()) > kDuckHoldUs) {
            // 状态已经回到空闲且过了保护窗口，说明这一轮（多半是误唤醒）结束，释放锁存
            ducked_.store(false);
        }
        const bool want_pause =
            user_pause_.load() || ducked_.load() || (ai_speaking_ && ai_speaking_());
        ApplyPause(want_pause);

        if (paused_.load()) {
            // 暂停中要判断"这一轮对话是不是已经结束了"。设备停在聆听态、但用户
            // 一直没出声，说明对话已经完了；这时不主动退出聆听，音乐会永远等下去
            // （AutoStop 模式下 tts:stop 后设备就停在 Listening，靠再按一次按键才回 Idle）。
            if (listening_ && listening_() && !(voice_active_ && voice_active_())) {
                if (++quiet_ticks_ >= kQuietTicksToLeaveListening) {
                    quiet_ticks_ = 0;
                    ESP_LOGI(TAG, "聆听静默 %d ms，退出聆听以恢复播放",
                             kQuietTicksToLeaveListening * 50);
                    if (leave_listening_) {
                        leave_listening_();
                    }
                }
            } else {
                quiet_ticks_ = 0;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        quiet_ticks_ = 0;

        // 2) 读文件填缓冲；上一轮没喂完的继续喂
        if (offset >= pending) {
            pending = 0;
            offset  = 0;
            if (!eos) {
                pending = fread(buf.get(), 1, kReadChunk, file);
                if (pending == 0) {
                    eos = true;
                    player_.Finish();
                }
            }
        }
        if (offset < pending) {
            offset += player_.Feed(buf.get() + offset, pending - offset);
        }

        // 3) 推进解码与输出（Write 阻塞在 I2S，天然限速）
        player_.Pump();

        const StreamPlayer::State state = player_.state();
        if (state == StreamPlayer::State::kError) {
            ESP_LOGE(TAG, "播放出错: %s", path.c_str());
            break;
        }
        if (eos && offset >= pending && state == StreamPlayer::State::kEos) {
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }

    player_.Stop();
    card_->Close(file);
    paused_.store(false);
    ESP_LOGI(TAG, "播放结束: %s", path.c_str());
}
