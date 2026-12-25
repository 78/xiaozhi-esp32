#include "sd_music_index.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "cjson_utils.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

    constexpr const char* TAG = "SdMusicIndex";

    const char* kAudioExts[] = {".mp3", ".wav", ".flac", ".aac", ".m4a",
                            ".ogg", ".opus", ".ts",  ".amr", ".pcm", ".adpcm"};

                            /// @brief 判断文件名是否是音频文件
    bool HasAudioExt(const std::string& name) 
    {
        const size_t dot = name.find_last_of('.');
        if (dot == std::string::npos) {
            return false;
        }
        std::string ext = name.substr(dot);
        for (char& c : ext) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        for (const char* e : kAudioExts) {
            if (ext == e) {
                return true;
            }
        }
        return false;
    }

    /// @brief 获取文件名
    /// @note "/儿歌/小星星.mp3" -> "小星星"
    std::string StemOf(const std::string& path) 
    {
        const size_t slash = path.find_last_of('/');
        std::string  name  = (slash == std::string::npos) ? path : path.substr(slash + 1);
        const size_t dot   = name.find_last_of('.');
        if (dot != std::string::npos && dot > 0) {
            name = name.substr(0, dot);
        }
        return name;
    }

    /// @brief 获取父目录
    std::string DirNameOf(const std::string& path) 
    {
        if (path.empty() || path == "/") {
            return "全部";
        }
        const size_t slash = path.find_last_of('/');
        return (slash == std::string::npos || slash + 1 >= path.size())
                ? path
                : path.substr(slash + 1);
    }

    /// @brief 文件路径拼接
    std::string JoinPath(const std::string& dir, const std::string& name) 
    {
        return dir == "/" ? "/" + name : dir + "/" + name;
    }

    /// @brief 大写字符转换为小写
    std::string ToLowerAscii(const std::string& s) 
    {
        std::string out = s;
        for (char& c : out) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return out;
    }

    /// @brief 判断当前位置是否是常见全角/中文标点
    bool IsUtf8Punctuation(const std::string& s, size_t pos, size_t& len) 
    {
        static const char* kPunct[] = {
            "，", "。", "！", "？", "、", "；", "：",
            "“", "”", "‘", "’", "（", "）",
            "《", "》", "【", "】", "「", "」", "『", "』",
            "·", "—", "…", "～", "　", "・",
        };
        for (const char* p : kPunct) {
            const size_t n = std::strlen(p);
            if (pos + n <= s.size() && s.compare(pos, n, p) == 0) {
                len = n;
                return true;
            }
        }
        return false;
    }

    /// @brief 归一化：小写、去掉空白/标点，保留中英文数字用于比较
    std::string NormalizeForMatch(const std::string& s) 
    {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c < 0x80) {
                if (c >= 'A' && c <= 'Z') {
                    out.push_back(static_cast<char>(c - 'A' + 'a'));
                } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                    out.push_back(static_cast<char>(c));
                }
                ++i;
                continue;
            }
            size_t skip = 0;
            if (IsUtf8Punctuation(s, i, skip)) {
                i += skip;
                continue;
            }
            out.push_back(s[i++]);
        }
        return out;
    }

    /// @brief 删掉查询里的指定 UTF-8 片段（如"的"）
    std::string RemoveAll(std::string s, const char* needle) 
    {
        const size_t n = std::strlen(needle);
        if (n == 0) return s;
        size_t pos = 0;
        while ((pos = s.find(needle, pos)) != std::string::npos) {
            s.erase(pos, n);
        }
        return s;
    }

    /// @brief 去掉音频扩展名（只认已知音频后缀，避免误伤歌名中的点）
    std::string StripAudioExt(const std::string& name) 
    {
        const size_t dot = name.find_last_of('.');
        if (dot == std::string::npos || dot == 0) {
            return name;
        }
        const std::string ext = ToLowerAscii(name.substr(dot));
        for (const char* e : kAudioExts) {
            if (ext == e) {
                return name.substr(0, dot);
            }
        }
        return name;
    }

    /// @brief 按空白和标点切成关键词（用于"周杰伦 晴天"这类多词查询）
    std::vector<std::string> TokenizeForMatch(const std::string& s) 
    {
        std::vector<std::string> tokens;
        std::string cur;
        auto flush = [&]() {
            std::string norm = NormalizeForMatch(cur);
            if (!norm.empty()) {
                tokens.push_back(std::move(norm));
            }
            cur.clear();
        };
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c < 0x80) {
                if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z')) {
                    cur.push_back(static_cast<char>(c));
                } else {
                    flush();
                }
                ++i;
                continue;
            }
            size_t skip = 0;
            if (IsUtf8Punctuation(s, i, skip)) {
                flush();
                i += skip;
            } else {
                cur.push_back(s[i++]);
            }
        }
        flush();
        return tokens;
    }

    /// @brief 去掉歌名开头的曲目序号："1.安眠奏" / "03 - 晴天" / "2、青花瓷" -> 去序号
    /// @note 序号后必须跟分隔符才算编号，避免误伤纯数字歌名
    std::string StripTrackNo(const std::string& name) 
    {
        size_t i = 0;
        while (i < name.size() && i < 3 && name[i] >= '0' && name[i] <= '9') {
            ++i;
        }
        if (i == 0 || i == name.size()) {
            return name;
        }
        const unsigned char c = static_cast<unsigned char>(name[i]);
        const bool ascii_sep = c < 0x80 &&
            !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'));
        size_t utf8_sep = 0;
        const bool has_utf8_sep = IsUtf8Punctuation(name, i, utf8_sep);
        if (!ascii_sep && !has_utf8_sep) {
            return name;
        }
        i += has_utf8_sep ? utf8_sep : 1;
        while (i < name.size() && (name[i] == ' ' || name[i] == '\t')) {
            ++i;
        }
        const std::string rest = name.substr(i);
        return rest.empty() ? name : rest;
    }

    /// @brief 路径归一化（目录 + 歌名，不含扩展名，且去掉曲目序号）
    std::string NormalizePathOf(const std::string& path) 
    {
        const size_t slash = path.find_last_of('/');
        const std::string dir = (slash == std::string::npos) ? "" : path.substr(0, slash);
        return NormalizeForMatch(dir) + NormalizeForMatch(StripTrackNo(StemOf(path)));
    }

    /// @brief 提取归一化串的 UTF-8 字符集合（去重）
    std::vector<std::string> CodepointsUnique(const std::string& s) 
    {
        std::vector<std::string> out;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            size_t n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
            if (i + n > s.size()) {
                n = 1;
            }
            std::string cp = s.substr(i, n);
            if (std::find(out.begin(), out.end(), cp) == out.end()) {
                out.push_back(std::move(cp));
            }
            i += n;
        }
        return out;
    }

    /// @brief 字符重合度兜底打分（"安眠曲" vs "安眠奏"）
    /// @note 仅在精确/前缀/包含/多词都不命中时启用，避免误伤正常结果
    int OverlapScore(const std::string& stem, const std::string& q) 
    {
        const auto a = CodepointsUnique(stem);
        const auto b = CodepointsUnique(q);
        if (a.size() < 2 || b.size() < 2) {
            return 0;
        }
        size_t common = 0;
        for (const auto& cp : a) {
            if (std::find(b.begin(), b.end(), cp) != b.end()) {
                ++common;
            }
        }
        const double ratio = static_cast<double>(common) / std::max(a.size(), b.size());
        if (common < 2 || ratio < 0.6) {
            return 0;
        }
        // 300~420，低于前缀命中(850)，单命中时仍可直接播放
        return 300 + static_cast<int>(ratio * 120);
    }

    /// @brief 单个查询串对一个候选的得分
    /// @note 精确 > 歌名前缀 > 歌名包含 > 路径前缀/包含；同档越短越接近
    int ScoreText(const std::string& stem, const std::string& path, const std::string& q) 
    {
        if (q.empty()) {
            return 0;
        }
        if (stem == q) {
            return 1000;
        }
        if (path == q) {
            return 950;
        }
        if (stem.rfind(q, 0) == 0) {
            return 850 - static_cast<int>(std::min<size_t>(stem.size() - q.size(), 150));
        }
        if (stem.find(q) != std::string::npos) {
            return 650 - static_cast<int>(std::min<size_t>(stem.size() - q.size(), 150));
        }
        if (path.rfind(q, 0) == 0) {
            return 450 - static_cast<int>(std::min<size_t>(path.size() - q.size(), 100));
        }
        if (path.find(q) != std::string::npos) {
            return 350 - static_cast<int>(std::min<size_t>(path.size() - q.size(), 100));
        }
        return 0;
    }

}  // namespace

SdMusicIndex& SdMusicIndex::GetInstance() {
    static SdMusicIndex instance;
    return instance;
}

/// @brief 创建唯一扫描任务
void SdMusicIndex::StartScan(SdCard* card) {
    card_ = card;
    if (scanning_.exchange(true)) return;

    if (xTaskCreate(TaskEntry, "sd_music_idx", 6144, this, 2, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "创建扫描任务失败");
        scanning_ = false;
    }
}

void SdMusicIndex::TaskEntry(void* arg) {
    auto* self = static_cast<SdMusicIndex*>(arg);
    if (self->card_ != nullptr && self->card_->IsMounted()) {
        std::lock_guard<std::mutex> lock(self->mtx_);
        self->ScanWithUnlock(*self->card_);
    }
    self->scanning_ = false;
    vTaskDelete(nullptr);
}

bool SdMusicIndex::Ensure(SdCard& card) {
    if (ready_.load()) {
        return true;
    }
    std::lock_guard<std::mutex> lock(mtx_);
    if (ready_.load()) {
        return true;
    }
    ScanWithUnlock(card);
    return ready_.load();
}

/// @brief 扫描并生成索引
void SdMusicIndex::ScanWithUnlock(SdCard& card) {
    cats_.clear();
    ScanDirWithUnlock(card, "/", 0);
    WriteRootIndexLocked(card);
    ready_ = true;
    ESP_LOGI(TAG, "索引完成：%u 个类别", static_cast<unsigned>(cats_.size()));
}

/// @brief 扫描目录
void SdMusicIndex::ScanDirWithUnlock(SdCard& card, const std::string& dir, int depth) {
    if (depth > kMaxDepth) return;

    std::vector<std::string> files;    // 本目录直属的音乐
    std::vector<std::string> subdirs;

    size_t index = 0;
    while (true) {
        std::string json;
        size_t      count = 0;
        const bool  more  = card.ListDir(dir, json, 4096, count, index);
        if (count == 0) {
            break;
        }
        CJsonUniquePtr arr(cJSON_Parse(json.c_str()));
        if (arr == nullptr) {
            break;
        }
        cJSON* item = nullptr;
        cJSON_ArrayForEach(item, arr.get()) {
            if (!cJSON_IsString(item) || item->valuestring == nullptr) {
                continue;
            }
            std::string name = item->valuestring;
            if (name.empty()) {
                continue;
            }
            if (name.back() == '/') {
                name.pop_back();
                const std::string child = JoinPath(dir, name);
                // 索引自己所在的目录不算类别
                if (name != ".xiaozhi") {
                    subdirs.push_back(child);
                }
                continue;
            }
            if (name == kIndexName || name == kRootIndexName) {
                continue;  // 索引文件本身不是音乐
            }
            if (!HasAudioExt(name)) {
                continue;
            }
            if (files.size() >= kMaxFiles) {
                break;
            }
            files.push_back(JoinPath(dir, name));
        }
        index += count;
        if (!more) {
            break;
        }
    }

    if (!files.empty()) {
        Category cat;
        cat.name  = DirNameOf(dir);
        cat.path  = dir;
        cat.files = files;

        // 不同父目录下可能同名（/儿歌 和 /故事/儿歌），重名后加序号
        for (const auto& exist : cats_) {
            if (exist.name == cat.name) {
                size_t n = 2;
                std::string candidate;
                do {
                    candidate = cat.name + "(" + std::to_string(n++) + ")";
                    bool taken = std::any_of(cats_.begin(), cats_.end(),
                                             [&](const Category& c) { return c.name == candidate; });
                    if (!taken) {
                        break;
                    }
                } while (n < 100);
                cat.name = candidate;
                break;
            }
        }

        WriteDirIndexWithUnlock(card, dir, files);
        cats_.push_back(std::move(cat));
    }

    for (const auto& d : subdirs) {
        if (cats_.size() >= 64) {
            break;
        }
        ScanDirWithUnlock(card, d, depth + 1);
    }
}

/// @brief 写入目录索引
void SdMusicIndex::WriteDirIndexWithUnlock(SdCard& card, const std::string& dir,
                                       const std::vector<std::string>& files) {
    CJsonUniquePtr root(cJSON_CreateObject());
    if (root == nullptr) {
        return;
    }
    cJSON_AddNumberToObject(root.get(), "v", 1);
    cJSON_AddStringToObject(root.get(), "dir", dir.c_str());
    cJSON_AddNumberToObject(root.get(), "count", static_cast<double>(files.size()));
    cJSON* arr = cJSON_AddArrayToObject(root.get(), "files");
    if (arr != nullptr) {
        for (const auto& f : files) {
            cJSON* one = cJSON_CreateObject();
            if (one == nullptr) {
                continue;
            }
            cJSON_AddStringToObject(one, "name", StemOf(f).c_str());
            cJSON_AddStringToObject(one, "path", f.c_str());
            cJSON_AddItemToArray(arr, one);
        }
    }

    CJsonStringUniquePtr text(cJSON_PrintUnformatted(root.get()));
    if (text == nullptr) {
        return;
    }
    const std::string path = JoinPath(dir, kIndexName);
    FILE*             fp   = card.Open(path, "w");
    if (fp == nullptr) {
        ESP_LOGW(TAG, "索引写入失败：%s", path.c_str());
        return;
    }
    card.Write(fp, text.get(), std::strlen(text.get()));
    card.Close(fp);
}

void SdMusicIndex::WriteRootIndexLocked(SdCard& card) {
    CJsonUniquePtr root(cJSON_CreateObject());
    if (root == nullptr) {
        return;
    }
    cJSON_AddNumberToObject(root.get(), "v", 1);
    cJSON_AddNumberToObject(root.get(), "categories_count",
                            static_cast<double>(cats_.size()));

    size_t total = 0;
    cJSON* arr   = cJSON_AddArrayToObject(root.get(), "categories");
    if (arr != nullptr) {
        for (const auto& c : cats_) {
            cJSON* one = cJSON_CreateObject();
            if (one == nullptr) {
                continue;
            }
            cJSON_AddStringToObject(one, "name", c.name.c_str());
            cJSON_AddStringToObject(one, "path", c.path.c_str());
            cJSON_AddNumberToObject(one, "songs", static_cast<double>(c.files.size()));
            cJSON_AddItemToArray(arr, one);
            total += c.files.size();
        }
    }
    cJSON_AddNumberToObject(root.get(), "total_songs", static_cast<double>(total));

    CJsonStringUniquePtr text(cJSON_PrintUnformatted(root.get()));
    if (text == nullptr) {
        return;
    }
    FILE* fp = card.Open(std::string("/") + kRootIndexName, "w");
    if (fp == nullptr) {
        ESP_LOGW(TAG, "类别索引写入失败");
        return;
    }
    card.Write(fp, text.get(), std::strlen(text.get()));
    card.Close(fp);
}

/// @brief 只要有歌的类别（轻量：只有名字与数量）
std::vector<SdMusicIndex::Brief> SdMusicIndex::List() const {
    std::vector<Brief> out;
    std::lock_guard<std::mutex> lock(mtx_);
    out.reserve(cats_.size());
    for (const auto& c : cats_) {
        out.push_back({c.name, c.path, c.files.size()});
    }
    return out;
}

/// @brief 随机挑一类并拷贝它的文件列表，用于"放点音乐"
bool SdMusicIndex::PickRandom(Category* out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (cats_.empty()) return false;

    const size_t pick = static_cast<size_t>(esp_random()) % cats_.size();
    if (out != nullptr) {
        *out = cats_[pick];
    }
    return true;
}

/// @brief 按类别名或路径查
bool SdMusicIndex::Find(const std::string& key, Category* out) const {
    if (key.empty()) return false;

    std::lock_guard<std::mutex> lock(mtx_);
    std::string want = ToLowerAscii(key);
    while (want.size() > 1 && want.back() == '/') {
        want.pop_back();
    }

    // 1) 名字完全一致
    for (const auto& c : cats_) {
        if (ToLowerAscii(c.name) == want) {
            if (out != nullptr) *out = c;
            return true;
        }
    }
    // 2) 路径一致
    for (const auto& c : cats_) {
        if (ToLowerAscii(c.path) == want) {
            if (out != nullptr) *out = c;
            return true;
        }
    }
    // 3) 名字包含（"儿歌" 命中 "儿歌(2)"、用户说"放点儿歌"）
    for (const auto& c : cats_) {
        if (ToLowerAscii(c.name).find(want) != std::string::npos) {
            if (out != nullptr) *out = c;
            return true;
        }
    }
    return false;
}

/// @brief 该类别的全部文件（含其子目录里的）
/// @note 搜索数量受 kMaxSearchCount 限制
std::vector<std::string> SdMusicIndex::FilesOf(const std::string& key) const {
    std::vector<std::string> out;
    std::string              base;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        std::string want = ToLowerAscii(key);
        while (want.size() > 1 && want.back() == '/') {
            want.pop_back();
        }
        const Category* hit = nullptr;
        for (const auto& c : cats_) {
            if (ToLowerAscii(c.name) == want || ToLowerAscii(c.path) == want) {
                hit = &c;
                break;
            }
        }
        if (hit == nullptr) {
            for (const auto& c : cats_) {
                if (ToLowerAscii(c.name).find(want) != std::string::npos) {
                    hit = &c;
                    break;
                }
            }
        }
        if (hit == nullptr) {
            return out;
        }
        base = hit->path;
        for (const auto& c : cats_) {
            const bool same = (c.path == base);
            const bool under = c.path.size() > base.size() &&
                               c.path.compare(0, base.size(), base) == 0 &&
                               c.path[base.size()] == '/';
            if (!same && !under) {
                continue;
            }
            out.insert(out.end(), c.files.begin(), c.files.end());
            if (out.size() >= kMaxFiles) {
                out.resize(kMaxFiles);
                break;
            }
        }
    }
    return out;
}

/// @brief 根目录下模糊搜索文件
std::vector<SdMusicIndex::Match> SdMusicIndex::Search(const std::string& keyword, size_t limit) const 
{
    std::vector<Match> out;
    const std::string query = StripAudioExt(keyword);
    const std::string q_norm = NormalizeForMatch(query);
    if (q_norm.empty() || limit == 0) {
        return out;
    }
    // 歌单常见写法："周杰伦的晴天" 相对 "周杰伦/晴天.mp3"，去掉"的"再试一次
    const std::string q_nodel = RemoveAll(q_norm, "的");
    const auto tokens = TokenizeForMatch(query);

    struct Hit {
        int         score;
        size_t      stem_len;
        std::string name;   // 本文件名（不含目录、不含扩展名）
        std::string path;
    };
    std::vector<Hit> hits;

    std::lock_guard<std::mutex> lock(mtx_);
    for (const auto& c : cats_) {
        for (const auto& f : c.files) {
            const std::string stem_norm = NormalizeForMatch(StripTrackNo(StemOf(f)));
            if (stem_norm.empty()) {
                continue;
            }
            const std::string path_norm = NormalizePathOf(f);

            int score = ScoreText(stem_norm, path_norm, q_norm);
            if (!q_nodel.empty() && q_nodel != q_norm) {
                const int alt = ScoreText(stem_norm, path_norm, q_nodel);
                if (alt > 0) {
                    score = std::max(score, alt - 20);
                }
            }
            // 多关键词（"周杰伦 晴天"）不连续命中时，要求所有词都出现在同一路径里
            if (score == 0 && tokens.size() >= 2) {
                bool all_stem = true;
                bool all_path = true;
                for (const auto& tok : tokens) {
                    if (stem_norm.find(tok) == std::string::npos) {
                        all_stem = false;
                    }
                    if (path_norm.find(tok) == std::string::npos) {
                        all_path = false;
                    }
                }
                if (all_stem) {
                    score = 500;
                } else if (all_path) {
                    score = 320;
                }
            }
            // 兜底：字形/近义字差异（"安眠曲" vs "安眠奏"），阈值从严避免误匹配
            if (score == 0) {
                score = OverlapScore(stem_norm, q_norm);
            }
            if (score > 0) {
                hits.push_back({score, stem_norm.size(), StemOf(f), f});
            }
        }
    }

    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.score != b.score) {
            return a.score > b.score;
        }
        if (a.stem_len != b.stem_len) {
            return a.stem_len < b.stem_len;
        }
        return a.path < b.path;
    });

    // 调试：打印搜索名、本文件名、分数，便于定位点歌匹配不准
    ESP_LOGI(TAG, "search \"%s\" (norm=\"%s\") -> %u hits",
             keyword.c_str(), q_norm.c_str(), static_cast<unsigned>(hits.size()));
    for (size_t i = 0; i < hits.size(); ++i) {
        ESP_LOGI(TAG, "  [%u] score=%d query=\"%s\" name=\"%s\" path=\"%s\"",
                 static_cast<unsigned>(i), hits[i].score, keyword.c_str(),
                 hits[i].name.c_str(), hits[i].path.c_str());
    }

    out.reserve(std::min(limit, hits.size()));
    for (const auto& h : hits) {
        if (out.size() >= limit) {
            break;
        }
        out.push_back({h.score, h.name, h.path});
    }
    return out;
}
