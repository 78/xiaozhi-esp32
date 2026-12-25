#ifndef SD_AUDIO_PLAYER_H
#define SD_AUDIO_PLAYER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "audio_codec.h"
#include "codec_audio_sink.h"
#include "my_audio.h"
#include "sd_card.h"

/**
 * @brief TF 卡音频文件播放器
 *
 * 用 my_audio_player 的 StreamPlayer 做解码 + 重采样，输出走 CodecAudioSink
 * （即复用板卡上 ES8311 已经建好的 I2S 通道），避免和 AudioService 抢 I2S。
 *
 * 播放队列跑在一个独立任务里：取歌 → 读文件 → Feed() → Pump()，一首接一首。
 * AI 说话时通过 SetAiSpeakingHook 注入的探测自动暂停，说完自动继续。
 */

/// @brief SD 卡音频文件播放器
class SdAudioPlayer {
public:
    SdAudioPlayer();
    ~SdAudioPlayer();

    SdAudioPlayer(const SdAudioPlayer&)            = delete;
    SdAudioPlayer& operator=(const SdAudioPlayer&) = delete;

    /// @brief 绑定板卡 codec 与 TF 卡，初始化播放器，只需调用一次
    /// @param card 用于路径归一化（相对路径 → /sdcard/...）与文件打开，不能为空
    bool Init(AudioCodec* codec, SdCard* card);

    /// @brief 输出活跃回调（用于通知 AudioService 续期功耗定时器）
    void SetOutputActiveHook(std::function<void()> hook) { active_hook_ = std::move(hook); }

    /// @brief AI 是否正在忙（非空闲状态）；返回 true 时本地播放自动暂停
    void SetAiSpeakingHook(std::function<bool()> hook) { ai_speaking_ = std::move(hook); }

    /// @brief 设备是否停在聆听态（本轮对话的 TTS 已播完，但麦克风还开着）
    void SetListeningHook(std::function<bool()> hook) { listening_ = std::move(hook); }

    /// @brief 主动结束本轮聆听，让设备回到空闲态
    /// @note 云端在 tts.stop 之后会把设备切到 Listening，若此时开始本地播放，
    ///       音乐会被「AI 优先」逻辑永久挂起，因此开播前要先退出聆听
    void SetLeaveListeningHook(std::function<void()> hook) { leave_listening_ = std::move(hook); }

    /// @brief 播放状态变化回调：开始出声时传 true，停止/播完传 false
    void SetPlaybackStateHook(std::function<void(bool)> hook) { playback_state_ = std::move(hook); }

    /// @brief 用户是否正在说话（VAD）
    /// @note 用于区分"停在聆听态等用户开口"和"对话已结束但状态没退"：
    ///       前者要一直让路，后者应当主动退出聆听把音乐接回来
    void SetVoiceDetectedHook(std::function<bool()> hook) { voice_active_ = std::move(hook); }

    /// @brief 立即让路：下一次播放循环立刻暂停，无需等状态机切到 Listening
    /// @note 唤醒词触发时调用。锁存会在设备回到空闲后自动释放，不影响后续播放。
    void SetDucked(bool ducked);

    /// @brief 播放单个文件（等价于替换队列后只放这一首）
    bool PlayFile(const std::string& path);

    /// @brief 播放一个队列
    /// @param files   文件绝对路径列表（调用方负责解析与过滤）
    /// @param loop    队列放完后是否回头重放
    /// @param append  true 表示追加到当前队列末尾，false 表示清空重排
    /// @param shuffle 循环回放时是否重新洗牌（保证每轮顺序都变）
    /// @note 任务未启动时会拉起播放任务；已经在播时追加的曲目会在下一首衔接点上生效
    bool PlayQueue(std::vector<std::string> files, bool loop, bool append, bool shuffle = false);

    /// @brief 停止播放、清空队列并释放输出设备
    void Stop();

    void    Pause();    void    Resume();
    void    SetVolume(uint8_t percent);
    uint8_t Volume() const { return volume_.load(); }

    bool        IsPlaying() const { return playing_.load(); }
    bool        IsPaused() const { return paused_.load(); }
    /// @brief 是否因为唤醒词而正在让路（用户主动对话中）
    bool        IsDucked() const { return ducked_.load(); }
    std::string CurrentFile() const;
    size_t      QueueSize() const;

private:
    static void TaskEntry(void* arg);
    void        TaskLoop();
    /// @brief 等本轮对话结束（必要时主动退出聆听），返回 false 表示中途被取消
    bool        WaitForDialogEnd();
    /// @brief 从队列取下一条，队列空返回 false
    bool        TakeNext(std::string& out);
    /// @brief 播一首，直到 EOS / 出错 / 被停止
    void        PlayOne(const std::string& path);
    void        ApplyPause(bool want);
    /// @brief 本轮对话是否仍在进行（TTS 出声 或 停在聆听态）
    bool        IsDialogActive() const;
    void        ClearQueue();
    /// @brief 无条件复位一轮播放会话：停任务、关 sink、清队列、清全部标志
    /// @note 幂等，可重复调用。新会话开播前必须先执行，否则会残留上一轮
    ///       的 task/sink/暂停/让路/等播报等状态（表现为"新歌点了，旧歌还在响"）
    void        ResetSession();

    std::unique_ptr<CodecAudioSink> sink_;
    StreamPlayer                    player_;
    SdCard*                         card_{nullptr};   ///< 不持有所有权
    std::function<void()>           active_hook_;
    std::function<bool()>           ai_speaking_;
    std::function<bool()>           listening_;
    std::function<void()>           leave_listening_;
    std::function<void(bool)>       playback_state_;
    std::function<bool()>           voice_active_;   ///< 用户是否正在说话（VAD）

    std::mutex                  session_mutex_;
    mutable std::mutex          queue_mutex_;
    std::vector<std::string>    queue_;                // 已解析好的曲目列表
    size_t                      queue_index_ = 0;      // 下一条要播的下标
    bool                        loop_        = false;
    bool                        shuffle_     = false;  // 循环回放时重新洗牌
    std::string                 current_;              // 正在播放的曲目

    std::atomic<TaskHandle_t>   task_{nullptr};
    std::atomic<bool>           stop_req_{false};
    std::atomic<bool>           playing_{false};
    std::atomic<bool>           paused_{false};
    std::atomic<bool>           user_pause_{false};
    std::atomic<bool>           ducked_{false};     // 淡出 
    std::atomic<uint8_t>        volume_{80};
    /// @brief 开播时本轮对话尚未结束，需要主动把设备从聆听态拉回空闲
    std::atomic<bool>           leave_dialog_pending_{false};
    std::atomic<int64_t>        duck_since_us_{0};

    /// @brief 停在聆听态且用户没出声的连续计数（每 50ms 一次），到阈值主动退出聆听
    int quiet_ticks_ = 0;

    bool ready_ = false;
};

#endif  // SD_AUDIO_PLAYER_H
