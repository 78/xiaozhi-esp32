#include "system_info.h"

#include <esp_app_desc.h>

namespace SystemInfo {

    /// @brief 生成 UserAgent 字符串
    std::string GetUserAgent() 
    {
        auto app_desc = esp_app_get_description();
        return std::string(BOARD_NAME "/") + app_desc->version;
    }

}  // namespace SystemInfo
