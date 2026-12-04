#include <stddef.h>
#include <string.h>
#include <cstring>
#include <sys/unistd.h>
#include <sys/stat.h>
#include <algorithm>
#include "esp_vfs.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "driver/gpio.h"
#include "sdmmc_cmd.h"
#include "esp_vfs_fat.h"

#include "sd_card.h"
#include "esp_log.h"

#define TAG "SdCard"

#define SD_CLK      GPIO_NUM_47
#define SD_CMD      GPIO_NUM_48
#define SD_D0       GPIO_NUM_21

SdCard::~SdCard()
{
    DeInit();
}


/// @brief 初始化 SDMMC 为 1-bit 模式，并挂载文件系统
bool SdCard::Init()
{
    if (mounted_) return true;


    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;                  // 使用 slot0 映射引脚

    // 关闭 4/8 线模式，确保 1-bit 模式
    host.flags = (host.flags & ~(SDMMC_HOST_FLAG_4BIT | SDMMC_HOST_FLAG_8BIT))
               | SDMMC_HOST_FLAG_1BIT;
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;   // 默认 20MHz，挂载不稳时先降到 SDMMC_FREQ_PROBING

    // 默认插槽配置，强调设置 1-bit 模式
    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.width = 1;

    // 配置引脚
    slot_config.clk = SD_CLK;
    slot_config.cmd = SD_CMD;
    slot_config.d0  = SD_D0;
    slot_config.d1  = GPIO_NUM_NC;
    slot_config.d2  = GPIO_NUM_NC;
    slot_config.d3  = GPIO_NUM_NC;

    // 卡座没有 CD/WP 引脚
    slot_config.cd = SDMMC_SLOT_NO_CD;
    slot_config.wp = SDMMC_SLOT_NO_WP;

    // 板上没有外部上拉，先借用内部上拉（约 45k，高速下偏弱，最好补 10k 外部上拉）
    #if CONFIG_ENABLE_INTERNAL_PULLUP
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP; 
    #endif

    // 文件系统挂载
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {};
    mount_config.format_if_mount_failed = false;
    mount_config.max_files = 8;
    mount_config.allocation_unit_size = 16 * 1024;
    sdmmc_card_t* card = nullptr;
    auto ret = esp_vfs_fat_sdmmc_mount(kMountPoint, &host, &slot_config, &mount_config, &card);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "TF 卡挂载失败: %s", esp_err_to_name(ret));
        card = nullptr;
        mounted_ = false;
        return false;
    }

    mounted_ = true;
    card_ = card;
    sdmmc_card_print_info(stdout, card_);
    ESP_LOGI(TAG, "TF 卡挂载成功，挂载点： %s", kMountPoint);

    return true;
}

/// @brief 卸载释放 SDMMC 资源
void SdCard::DeInit()
{
    if (!mounted_ || card_ == nullptr) return;

    auto ret = esp_vfs_fat_sdcard_unmount(kMountPoint, card_);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "TF 卡卸载失败: %s", esp_err_to_name(ret));
    }
    card_ = nullptr;
    mounted_ = false;
}

/// @brief 获取资源的绝对路径
std::string SdCard::FullPath(const std::string& path)
{
    const std::string root = kMountPoint;
    // 严格的挂载点前缀判断：/sdcard 或 /sdcard/...
    // 不能用简单前缀，否则 /sdcard2/x 会被误认为已在挂载点内
    const bool under_root =
        path == root ||
        (path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
         path[root.size()] == '/');
    if (under_root) return path;

    std::string relative_path = path;
    while (!relative_path.empty() && relative_path.front() == '/') {
        relative_path.erase(relative_path.begin());
    }
    return std::string(kMountPoint) + "/" + relative_path;
}

/// @brief 确保父目录存在
bool SdCard::EnsureParentDir(const std::string& path)
{
    size_t slash_pos = path.find_last_of('/');
    if (slash_pos == std::string::npos) return true;

    const std::string dir = path.substr(0, slash_pos);
    const size_t root_len = std::string(kMountPoint).size();
    if (dir.size() <= root_len) return true;

    // 逐级创建（已经存在不算失败）
    for (size_t i = root_len + 1; i<= dir.size(); i++) {
        if (i != dir.size() && dir[i] != '/') continue;

        const std::string sub = dir.substr(0, i);
        if (mkdir(sub.c_str(), 0777) != 0 && errno != EEXIST) {
            ESP_LOGE(TAG, "创建目录 %s 失败, errno=%d", sub.c_str(), errno);
            return false;
        }
    }

    return true;
}

/// @brief 获取目录下的文件列表（流式读取）
/// @param path 目标目录，支持 "/sdcard/" or "/sdcard" 格式指示目录
/// @param json 存放位置，以["目录1/"，"目录2/", "文件1.txt", "文件2.txt", ...]形式存储
/// @param capacity json字符串缓冲区最大使用容量
/// @param count 本次读取的文件/目录个数
/// @param index 开始的文件名读取索引
/// @return 是否还未读取完毕
bool SdCard::ListDir(const std::string& path, std::string& json,
                     size_t capacity, size_t& count, size_t index) const
{
    json = "[]";
    count = 0;

    if (!mounted_) {
        ESP_LOGW(TAG, "SD卡未挂载");
        return false;
    }
    if (capacity < 512) {
        ESP_LOGW(TAG, "缓冲区容量太小: %u (至少需要512)", (unsigned)capacity);
        return false;
    }

    const std::string full_path = FullPath(path);
    DIR* dir = opendir(full_path.c_str());
    if (dir == nullptr) {
        ESP_LOGW(TAG, "打开目录 %s 失败, errno=%d", full_path.c_str(), errno);
        return false;
    }

    size_t seen = 0;
    bool   more = false;
    json        = "[";

    while (auto* entry = readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 ||
            std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        if (seen < index) { ++seen; continue; }

        // 类型判断
        bool is_dir = false;
        if (entry->d_type == DT_DIR) {
            is_dir = true;
        } else if (entry->d_type == DT_REG) {
            is_dir = false;
        } else {
            const std::string child = full_path + "/" + entry->d_name;
            struct stat st = {};
            is_dir = (stat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
        }

        std::string item;
        if (count > 0) item += ',';
        item += '"';

        for (const char* p = entry->d_name; *p; ++p) {
            const unsigned char ch = static_cast<unsigned char>(*p);
            switch (ch) {
              case '"':  item += R"(\")"; break;
              case '\\': item += R"(\\)"; break;
              case '\n': item += R"(\n)"; break;
              case '\r': item += R"(\r)"; break;
              case '\t': item += R"(\t)"; break;
              case '\b': item += R"(\b)"; break;
              case '\f': item += R"(\f)"; break;
              default:
                if (ch < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
                    item += buf;
                } else {
                    item += static_cast<char>(ch);
                }
            }
        }
        if (is_dir) item += '/';
        item += '"';

        if (json.size() + item.size() + 1 > capacity) {
            more = true;
            break;
        }

        json += item;
        ++count;
        ++seen;
    }

    json += ']';
    closedir(dir);
    return more;
}


/// @brief 判断文件/目录是否存在
bool SdCard::Exists(const std::string& path) const
{
    if (!mounted_) return false;

    struct stat st = {};
    return stat(FullPath(path).c_str(), &st) == 0;
}

/// @brief 打开某个文件
/// @note 文件不存在时会自动创建
FILE* SdCard::Open(const std::string& path, const std::string& mode)
{
    if (!mounted_ || mode.empty()) return nullptr;

    const std::string full_path = FullPath(path);

    // 假设父目录已存在时
    FILE* fp = fopen(full_path.c_str(), mode.c_str());

    // 只有"写模式 + ENOENT"才可能是父目录缺失，建目录后重试一次
    //   - "r"/"rb"/"r+"：文件必须存在，ENOENT 就是文件不存在，不该建目录
    //   - "w"/"a"/"w+"/"a+"：ENOENT 说明父目录链缺了，建它
    //   - 其他 errno（EACCES/ENOSPC/ENOTDIR）：不是目录缺失，不重试
    if (fp == nullptr && errno == ENOENT
        && mode.find_first_of("wa") != std::string::npos)
    {
        if (!EnsureParentDir(full_path)) {
            ESP_LOGE(TAG, "父目录创建失败: %s", full_path.c_str());
            return nullptr;
        }
        fp = fopen(full_path.c_str(), mode.c_str());
    }

    if (fp == nullptr) {
        ESP_LOGW(TAG, "打开文件 %s (mode=%s) 失败, errno=%d",
                 full_path.c_str(), mode.c_str(), errno);
    }
    return fp;
}

/// @brief 关闭某个文件
bool SdCard::Close(FILE* file)
{
    return (file  == nullptr) ? false : (fclose(file) == 0);
}

/// @brief 读取文件内容（流式）
/// @param file 文件指针
/// @param buffer 目的缓冲区
/// @param capacity 缓冲区大小
/// @param read_size 本次读取大小；为 0 表示已到文件末尾
/// @return 返回 false 表示读出错；read_size == 0 表示已到文件末尾
/// @note 调用方应写成 while (Read(...) && read_size > 0)，
///       不要用返回值判断是否读完，否则最后一块不满缓冲区的数据会被丢弃
bool SdCard::Read(FILE* file, void* buffer,const size_t capacity, size_t& read_size)
{
    read_size = 0;

    if (file == nullptr || buffer == nullptr || capacity == 0) return false;

    read_size = fread(buffer, 1, capacity, file);

    if (ferror(file)) {
        ESP_LOGE(TAG, "读取文件失败, errno=%d", errno);
        read_size = 0;
        return false;
    }

    return true;
}

/// @brief 写入文件
bool SdCard::Write(FILE* file, const void* buffer, const size_t capacity)
{
    if (file == nullptr || buffer == nullptr || capacity == 0) return false;

    const auto written = fwrite(buffer, 1, capacity, file);
    if (written != capacity) {
        ESP_LOGE(TAG, "写入文件失败, errno=%d", errno);
        return false;
    }

    return true;
}

/// @brief 递归创建目录
/// @note 如果目录已经存在，则不会报错
bool SdCard::Mkdir(const std::string& path)
{
    if (!mounted_) {
        ESP_LOGE(TAG, "SD卡未挂载");
        return false;
    }

    std::string dir = FullPath(path);
    constexpr size_t mount_len = std::strlen(kMountPoint);   

    // 去掉末尾的 '/'（但不要动挂载点本身）
    while (dir.size() > mount_len && dir.back() == '/') {
        dir.pop_back();
    }

    // 目标就是挂载点或更短，无需创建
    if (dir.size() <= mount_len) {
        return true;
    }

    // 从挂载点之后开始，遇到 '/' 或末尾就 mkdir 到该位置
    // 例：/sdcard/logs/2024
    //   pos=12（logs 后的 '/'）→ mkdir /sdcard/logs
    //   pos=17（=size()）      → mkdir /sdcard/logs/2024
    for (size_t pos = mount_len + 1; pos <= dir.size(); ++pos) {
        if (pos < dir.size() && dir[pos] != '/') {
            continue;
        }
        const std::string sub = dir.substr(0, pos);
        if (mkdir(sub.c_str(), 0777) != 0 && errno != EEXIST) {
            ESP_LOGE(TAG, "创建目录 %s 失败, errno=%d", sub.c_str(), errno);
            return false;
        }
    }

    return true;
}




