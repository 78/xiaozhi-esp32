#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

constexpr std::size_t CUSTOM_ACTION_MAX_COUNT = 8;
constexpr std::size_t CUSTOM_ACTION_MAX_FRAMES = 64;
constexpr std::size_t CUSTOM_ACTION_ID_SIZE = 16;
constexpr std::size_t CUSTOM_ACTION_NAME_SIZE = 64;
constexpr std::size_t CUSTOM_ACTION_DESCRIPTION_SIZE = 128;

struct CustomActionFrame {
    uint16_t DurationMs;
    uint8_t Angles[8];
};

class CustomActionStore {
public:
    bool Init();

    // 处理一行 @QACT 命令；空字符串表示该行不是动作上传协议。
    std::string HandleLine(const char* text);

    bool HasAction(const std::string& action_id) const;
    std::size_t GetFrameCount(const std::string& action_id) const;
    bool GetFrame(const std::string& action_id, std::size_t index, CustomActionFrame& frame) const;
    std::string ListJson() const;
    bool IsUploadActive() const;
    bool StorageReady_ = false;
private:
    struct StoredAction {
        uint8_t Valid;
        char Id[CUSTOM_ACTION_ID_SIZE];
        char Name[CUSTOM_ACTION_NAME_SIZE];
        char Description[CUSTOM_ACTION_DESCRIPTION_SIZE];
        uint8_t FrameCount;
        CustomActionFrame Frames[CUSTOM_ACTION_MAX_FRAMES];
    };

    static uint32_t UpdateChecksum(uint32_t checksum, std::size_t index,
                                   const CustomActionFrame& frame);
    static std::string EscapeJson(const char* text);
    static bool CopyText(char* destination, std::size_t capacity, const std::string& value);
    static bool IsValidActionId(const std::string& action_id);

    int FindActionLocked(const std::string& action_id) const;
    bool SaveLocked(std::size_t index, const StoredAction& action);
    std::string BeginUpload(const std::string& action_id, std::size_t frame_count);
    std::string SetPendingText(const char* field, const std::string& value);
    std::string AddPendingFrame(std::size_t index, uint16_t duration_ms, const uint8_t angles[8]);
    std::string FinishUpload(uint32_t checksum);

    mutable std::mutex Mutex_;
    StoredAction Actions_[CUSTOM_ACTION_MAX_COUNT]{};
    StoredAction Pending_{};
    std::size_t PendingReceivedFrames_ = 0;
    uint32_t PendingChecksum_ = 2166136261u;
    bool UploadActive_ = false;
};
