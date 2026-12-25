#ifndef SD_MUSIC_INDEX_H
#define SD_MUSIC_INDEX_H

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

#include "sd_card.h"

/**
 * @brief TF 卡音乐索引
 *
 * 开机扫一遍卡，按"目录 = 类别"建索引：
 *   - 每个有歌的目录写一份 `.xzaudio.json`（歌名 + 相对路径）
 *   - 根目录写 `.xzaudio_all.json`（类别名 + 路径 + 首数），工具读它就能直接回答
 *     "有哪些音乐"，不用每次遍历整卡
 *
 * 索引同时常驻内存（cats_），工具调用直接查内存；若开机扫描还没跑完，Ensure()
 * 会同步补一次扫描。TF 卡被电脑改过也没关系 —— 每次开机都会重建。
 */

/// @brief 音频索引、加速
class SdMusicIndex {
public:
    static constexpr const char* kIndexName    = ".xz.audio.sub.json";      // 子目录默认索引名
    static constexpr const char* kRootIndexName = ".xz.audio.root.json";    // 根目录默认索引名

    static constexpr size_t kMaxFiles = 400;    // TF 卡索引上限
    static constexpr int kMaxDepth = 4;         // 目录递归深度，/a/b/c/d

    /// @brief 摘要信息
    struct Category {
        std::string              name;      // 展示名（目录名；根目录散歌叫"全部"）
        std::string              path;      // 相对挂载点，"/儿歌"
        std::vector<std::string> files;     // 音乐文件相对路径，"/儿歌/小星星.mp3"
    };

    /// @brief 目录简介
    /// @note 让服务器知道简要信息（轻量）
    struct Brief {
        std::string name;   // 目录（类别）
        std::string path;   // 路径
        size_t      songs;  // 音乐数量
    };

    /// @brief 搜索结果（按匹配度降序）
    struct Match {
        int         score;  // 相关度，越高越可信
        std::string name;   // 本文件名（不含目录、不含扩展名），调试/展示用
        std::string path;   // 相对挂载点路径
    };

    static SdMusicIndex& GetInstance();
    void StartScan(SdCard* card);
    bool Ensure(SdCard& card);
    bool Ready() const { return ready_.load(); }
    std::vector<Brief> List() const;
    bool PickRandom(Category* out) const;
    bool Find(const std::string& key, Category* out) const;
    std::vector<std::string> FilesOf(const std::string& key) const;
    std::vector<Match> Search(const std::string& keyword, size_t limit) const;

private:
    SdMusicIndex()  = default;
    ~SdMusicIndex() = default;
    SdMusicIndex(const SdMusicIndex&)            = delete;
    SdMusicIndex& operator=(const SdMusicIndex&) = delete;

    static void TaskEntry(void* arg);

    void ScanWithUnlock(SdCard& card);
    void ScanDirWithUnlock(SdCard& card, const std::string& dir, int depth);
    void WriteDirIndexWithUnlock(SdCard& card, const std::string& dir,
                             const std::vector<std::string>& files);
    void WriteRootIndexLocked(SdCard& card);

    mutable std::mutex    mtx_;
    std::vector<Category> cats_;
    std::atomic<bool>     ready_{false};
    std::atomic<bool>     scanning_{false};
    SdCard*               card_{nullptr};
};

#endif  // SD_MUSIC_INDEX_H
