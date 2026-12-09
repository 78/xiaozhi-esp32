#ifndef _XIAOZHI_SD_CARD_H_
#define _XIAOZHI_SD_CARD_H_

#include <string>
#include "sd_protocol_types.h"

#define CONFIG_ENABLE_INTERNAL_PULLUP   false       // JiuChuan-S3板上有外部上拉（移植时需确认，如没有则启用该配置）
#define CONFIG_DEFAULT_MOUNT_POINT      "/sdcard"   // 默认挂载点

class SdCard {
public:
    static constexpr const char* kMountPoint = CONFIG_DEFAULT_MOUNT_POINT;
    SdCard() = default;
    ~SdCard();

    SdCard(const SdCard&) = delete;
    SdCard& operator=(const SdCard&) = delete;

    bool Init();
    void DeInit();
    bool IsMounted() const { return mounted_; }
    sdmmc_card_t* GetCard() const { return card_; }
    std::string GetMountPoint() const { return kMountPoint; }

    bool ListDir(const std::string& path, std::string& json, size_t capacity, size_t& count, size_t index = 0) const;
    bool Exists(const std::string& path) const;

    FILE* Open(const std::string& path, const std::string& mode);
    bool Close(FILE* file);
    bool Read(FILE* file, void* buffer, const size_t capacity, size_t& read_size);
    bool Write(FILE* file, const void* buffer, const size_t capacity);

    bool Mkdir(const std::string& path);

private:

    static std::string FullPath(const std::string& path);
    static bool EnsureParentDir(const std::string& path);

    sdmmc_card_t*   card_{nullptr};
    bool            mounted_{false};
};

#endif //_XIAOZHI_SD_CARD_H_