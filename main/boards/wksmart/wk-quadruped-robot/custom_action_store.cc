#include "custom_action_store.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include <nvs.h>
#include <esp_log.h>
namespace {
constexpr char NVS_NAMESPACE[] = "quadruped";
constexpr char NVS_KEY[] = "actions_v1";
constexpr uint32_t FNV_PRIME = 16777619u;

std::string TrimLine(std::string value) {
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n')) {
        value.pop_back();
    }
    return value;
}

std::string CommandValue(const std::string& line) {
    const std::size_t first_space = line.find(' ');
    if (first_space == std::string::npos) {
        return {};
    }
    const std::size_t second_space = line.find(' ', first_space + 1);
    if (second_space == std::string::npos) {
        return {};
    }
    return line.substr(second_space + 1);
}

bool ParseUnsigned(const std::string& value, int base, unsigned long& result) {
    if (value.empty()) {
        return false;
    }
    char* end = nullptr;
    result = std::strtoul(value.c_str(), &end, base);
    return end != value.c_str() && *end == '\0';
}
}  // namespace

bool CustomActionStore::Init() {
    std::lock_guard<std::mutex> lock(Mutex_);
    StorageReady_ = false;
    UploadActive_ = false;
    std::memset(Actions_, 0, sizeof(Actions_));

    nvs_handle_t handle;
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        ESP_LOGE("CustomActionStore", "nvs_open failed: %s",
                 esp_err_to_name(result));
        return false;
    }

    // 先读取旧格式，兼容之前已经保存的动作。
    size_t size = sizeof(Actions_);
    result = nvs_get_blob(handle, NVS_KEY, Actions_, &size);
    const bool has_legacy = result == ESP_OK;

    if (result == ESP_ERR_NVS_NOT_FOUND) {
        result = ESP_OK;
    } else if (result == ESP_OK && size != sizeof(Actions_)) {
        result = ESP_ERR_NVS_INVALID_LENGTH;
    }

    // 每个动作使用一个独立键名：act_0 到 act_7。
    for (std::size_t i = 0;
         i < CUSTOM_ACTION_MAX_COUNT && result == ESP_OK; ++i) {
        const std::string key = "act_" + std::to_string(i);
        StoredAction saved{};
        size = sizeof(saved);

        result = nvs_get_blob(handle, key.c_str(), &saved, &size);
        if (result == ESP_OK) {
            if (size != sizeof(saved)) {
                result = ESP_ERR_NVS_INVALID_LENGTH;
                break;
            }

            // 已有新格式时优先使用，支持迁移中断后继续启动。
            Actions_[i] = saved;
        } else if (result == ESP_ERR_NVS_NOT_FOUND) {
            result = ESP_OK;

            // 只迁移有效动作，不保存空槽位。
            if (has_legacy && Actions_[i].Valid) {
                result = nvs_set_blob(
                    handle, key.c_str(), &Actions_[i], sizeof(Actions_[i]));
            }
        }
    }

    // 所有动作成功提交之后，才删除旧的整库数据。
    if (result == ESP_OK && has_legacy) {
        result = nvs_commit(handle);
        if (result == ESP_OK) {
            result = nvs_erase_key(handle, NVS_KEY);
        }
        if (result == ESP_OK) {
            result = nvs_commit(handle);
        }
    }

    nvs_close(handle);

    if (result != ESP_OK) {
        ESP_LOGE("CustomActionStore", "Load/migrate failed: %s",
                 esp_err_to_name(result));
        std::memset(Actions_, 0, sizeof(Actions_));
        return false;
    }

    StorageReady_ = true;
    return true;
}

uint32_t CustomActionStore::UpdateChecksum(uint32_t checksum, std::size_t index,
                                           const CustomActionFrame& frame) {
    const uint8_t index_bytes[2] = {
        static_cast<uint8_t>(index & 0xFF),
        static_cast<uint8_t>((index >> 8) & 0xFF),
    };
    const uint8_t duration_bytes[2] = {
        static_cast<uint8_t>(frame.DurationMs & 0xFF),
        static_cast<uint8_t>((frame.DurationMs >> 8) & 0xFF),
    };
    for (const uint8_t value : index_bytes) {
        checksum = (checksum ^ value) * FNV_PRIME;
    }
    for (const uint8_t value : duration_bytes) {
        checksum = (checksum ^ value) * FNV_PRIME;
    }
    for (const uint8_t value : frame.Angles) {
        checksum = (checksum ^ value) * FNV_PRIME;
    }
    return checksum;
}

bool CustomActionStore::CopyText(char* destination, std::size_t capacity,
                                 const std::string& value) {
    if (value.find_first_of("\r\n") != std::string::npos || value.size() >= capacity) {
        return false;
    }
    std::memset(destination, 0, capacity);
    std::memcpy(destination, value.data(), value.size());
    return true;
}

bool CustomActionStore::IsValidActionId(const std::string& action_id) {
    if (action_id.empty() || action_id.size() >= CUSTOM_ACTION_ID_SIZE) {
        return false;
    }
    for (const unsigned char value : action_id) {
        if (!(std::isalnum(value) || value == '_' || value == '-')) {
            return false;
        }
    }
    return true;
}

int CustomActionStore::FindActionLocked(const std::string& action_id) const {
    for (std::size_t index = 0; index < CUSTOM_ACTION_MAX_COUNT; ++index) {
        if (Actions_[index].Valid && Actions_[index].Id == action_id) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool CustomActionStore::SaveLocked(
    std::size_t index, const StoredAction& action) {
    if (!StorageReady_ || index >= CUSTOM_ACTION_MAX_COUNT) {
        return false;
    }

    nvs_handle_t handle;
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        ESP_LOGE("CustomActionStore", "nvs_open failed: %s",
                 esp_err_to_name(result));
        return false;
    }

    const std::string key = "act_" + std::to_string(index);
    result = nvs_set_blob(handle, key.c_str(), &action, sizeof(action));

    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }

    nvs_close(handle);

    if (result != ESP_OK) {
        ESP_LOGE("CustomActionStore", "Save %s (%u bytes) failed: %s",
                 key.c_str(), static_cast<unsigned>(sizeof(action)),
                 esp_err_to_name(result));
        return false;
    }

    return true;
}
std::string CustomActionStore::BeginUpload(const std::string& action_id, std::size_t frame_count) {
    std::lock_guard<std::mutex> lock(Mutex_);
     if (!StorageReady_) {
        return "ERR STORAGE\n";
    }
    if (UploadActive_) {
        return "ERR BUSY\n";
    }
    if (!IsValidActionId(action_id) || frame_count == 0 || frame_count > CUSTOM_ACTION_MAX_FRAMES) {
        return "ERR ACTION\n";
    }
    std::memset(&Pending_, 0, sizeof(Pending_));
    Pending_.Valid = 1;
    if (!CopyText(Pending_.Id, sizeof(Pending_.Id), action_id)) {
        return "ERR ACTION\n";
    }
    Pending_.FrameCount = static_cast<uint8_t>(frame_count);
    PendingReceivedFrames_ = 0;
    PendingChecksum_ = 2166136261u;
    UploadActive_ = true;
    return "OK BEGIN\n";
}

std::string CustomActionStore::SetPendingText(const char* field, const std::string& value) {
    std::lock_guard<std::mutex> lock(Mutex_);
    if (!UploadActive_) {
        return "ERR STATE\n";
    }
    char* destination = std::strcmp(field, "NAME") == 0 ? Pending_.Name : Pending_.Description;
    const std::size_t capacity =
        std::strcmp(field, "NAME") == 0 ? sizeof(Pending_.Name) : sizeof(Pending_.Description);
    if (!CopyText(destination, capacity, value)) {
        return "ERR TEXT\n";
    }
    return std::string("OK ") + field + "\n";
}

std::string CustomActionStore::AddPendingFrame(std::size_t index, uint16_t duration_ms,
                                               const uint8_t angles[8]) {
    std::lock_guard<std::mutex> lock(Mutex_);
    if (!UploadActive_ || index != PendingReceivedFrames_ || index >= Pending_.FrameCount ||
        duration_ms < 20 || duration_ms > 60000) {
        return "ERR FRAME\n";
    }
    for (std::size_t angle_index = 0; angle_index < 8; ++angle_index) {
        if (angles[angle_index] > 180) {
            return "ERR ANGLE\n";
        }
    }
    Pending_.Frames[index].DurationMs = duration_ms;
    std::memcpy(Pending_.Frames[index].Angles, angles, 8);
    PendingChecksum_ = UpdateChecksum(PendingChecksum_, index, Pending_.Frames[index]);
    ++PendingReceivedFrames_;
    return "OK FRAME " + std::to_string(index) + "\n";
}

std::string CustomActionStore::FinishUpload(uint32_t checksum) {
    std::lock_guard<std::mutex> lock(Mutex_);
    if (!UploadActive_ || PendingReceivedFrames_ != Pending_.FrameCount ||
        PendingChecksum_ != checksum) {
        UploadActive_ = false;
        return "ERR CHECKSUM\n";
    }
    int index = FindActionLocked(Pending_.Id);
    if (index < 0) {
        for (std::size_t candidate = 0; candidate < CUSTOM_ACTION_MAX_COUNT; ++candidate) {
            if (!Actions_[candidate].Valid) {
                index = static_cast<int>(candidate);
                break;
            }
        }
    }
    if (index < 0) {
        UploadActive_ = false;
        return "ERR FULL\n";
    }
    if (!SaveLocked(static_cast<std::size_t>(index), Pending_)) {
        UploadActive_ = false;
        return "ERR SAVE\n";
    }

    // Flash 保存成功后，才让新动作出现在列表中并允许播放。
    Actions_[index] = Pending_;
    UploadActive_ = false;
    std::memset(&Pending_, 0, sizeof(Pending_));
    return "OK END\n";
}

std::string CustomActionStore::EscapeJson(const char* text) {
    std::string result;
    for (const unsigned char value : std::string(text)) {
        if (value == '\\' || value == '"') {
            result.push_back('\\');
        }
        result.push_back(static_cast<char>(value));
    }
    return result;
}

std::string CustomActionStore::HandleLine(const char* text) {
    if (text == nullptr) {
        return {};
    }
    const std::string line = TrimLine(text);
    if (line.rfind("@QACT ", 0) != 0) {
        return {};
    }
    std::istringstream stream(line);
    std::string prefix;
    std::string command;
    stream >> prefix >> command;
    if (command == "BEGIN") {
        std::string action_id;
        std::string count_text;
        stream >> action_id >> count_text;
        unsigned long count = 0;
        if (!ParseUnsigned(count_text, 10, count)) {
            return "ERR ACTION\n";
        }
        return BeginUpload(action_id, count);
    }
    if (command == "NAME" || command == "DESC") {
        return SetPendingText(command.c_str(), CommandValue(line));
    }
    if (command == "FRAME") {
        std::size_t index = 0;
        unsigned long duration = 0;
        stream >> index >> duration;
        uint8_t angles[8]{};
        int angle = 0;
        for (auto& value : angles) {
            if (!(stream >> angle) || angle < 0 || angle > 180) {
                return "ERR ANGLE\n";
            }
            value = static_cast<uint8_t>(angle);
        }
        if (duration > 60000) {
            return "ERR FRAME\n";
        }
        return AddPendingFrame(index, static_cast<uint16_t>(duration), angles);
    }
    if (command == "END") {
        std::string checksum_text;
        stream >> checksum_text;
        unsigned long checksum = 0;
        if (!ParseUnsigned(checksum_text, 16, checksum)) {
            return "ERR CHECKSUM\n";
        }
        return FinishUpload(static_cast<uint32_t>(checksum));
    }
    if (command == "LIST") {
        return ListJson() + "\n";
    }
    return "ERR COMMAND\n";
}

bool CustomActionStore::HasAction(const std::string& action_id) const {
    std::lock_guard<std::mutex> lock(Mutex_);
    return FindActionLocked(action_id) >= 0;
}

std::size_t CustomActionStore::GetFrameCount(const std::string& action_id) const {
    std::lock_guard<std::mutex> lock(Mutex_);
    const int index = FindActionLocked(action_id);
    return index < 0 ? 0 : Actions_[index].FrameCount;
}

bool CustomActionStore::GetFrame(const std::string& action_id, std::size_t index,
                                 CustomActionFrame& frame) const {
    std::lock_guard<std::mutex> lock(Mutex_);
    const int action_index = FindActionLocked(action_id);
    if (action_index < 0 || index >= Actions_[action_index].FrameCount) {
        return false;
    }
    frame = Actions_[action_index].Frames[index];
    return true;
}

std::string CustomActionStore::ListJson() const {
    std::lock_guard<std::mutex> lock(Mutex_);
    std::string result = "{\"actions\":[";
    bool first = true;
    for (const auto& action : Actions_) {
        if (!action.Valid) {
            continue;
        }
        if (!first) {
            result += ",";
        }
        first = false;
        result += "{\"id\":\"" + EscapeJson(action.Id) + "\",\"name\":\"" +
                  EscapeJson(action.Name) + "\",\"description\":\"" +
                  EscapeJson(action.Description) + "\"}";
    }
    result += "]}";
    return result;
}

bool CustomActionStore::IsUploadActive() const {
    std::lock_guard<std::mutex> lock(Mutex_);
    return UploadActive_;
}
