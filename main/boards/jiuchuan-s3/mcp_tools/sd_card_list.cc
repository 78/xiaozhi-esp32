#include "board_mcp_tool.h"
#include <esp_random.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>
#include "sd_audio_player.h"
#include "sd_card.h"
#include "sd_music_index.h"


constexpr size_t kReadBufferSize = 4096;    // 读取文件时，每次读取的缓冲区大小(内存大可调大)

/// @brief 路径是否为目录
bool BoardMcpTool::IsDirectoryPath(const std::string& path)
{
    struct stat st = {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

/// @brief 洗牌，打乱文件顺序
void BoardMcpTool::ShuffleFiles(std::vector<std::string>& files)
{
    for (size_t i = files.size(); i > 1; --i) {
        const size_t j = static_cast<size_t>(esp_random()) % i;
        std::swap(files[i - 1], files[j]);
    }
}

///@brief 将字符串转为小写
std::string BoardMcpTool::ToLowerAscii(const std::string& s)
{
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// @brief 路径是否为音频文件
/// @note 增加音频文件需要更新这个函数
bool BoardMcpTool::HasAudioExtension(const std::string& name)
{
    static const char* kExts[] = {".mp3",  ".wav", ".flac", ".aac", ".m4a",  ".ogg",
                                  ".opus", ".ts",  ".amr",  ".pcm", ".adpcm"};
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;

    std::string ext = ToLowerAscii(name.substr(dot + 1));

    for (const char* e : kExts) {
        if (ext == e) return true;
    }
    return false;
}

/// @brief 收集目录下的音频文件（只扫一层，跳过子目录）
void BoardMcpTool::CollectAudioFiles(SdCard& card, const std::string& dir, std::vector<std::string>& out)
{
    size_t index = 0;
    while (out.size() < kMaxQueueFiles) {
        std::string json;
        size_t count = 0;
        const bool more = card.ListDir(dir, json, kReadBufferSize, count, index);
        if (count == 0) {
            break;
        }

        CJsonUniquePtr entries(cJSON_Parse(json.c_str()));
        cJSON* item = nullptr;
        cJSON_ArrayForEach (item, entries.get()) {
            if (!cJSON_IsString(item) || item->valuestring == nullptr) {
                continue;
            }
            const std::string name = item->valuestring;
            // 目录在 ListDir 里以 '/' 结尾
            if (name.empty() || name.back() == '/' || !HasAudioExtension(name)) {
                continue;
            }
            out.push_back(dir + "/" + name);
            if (out.size() >= kMaxQueueFiles) {
                break;
            }
        }

        index += count;
        if (!more) {
            break;
        }
    }
}

/// @brief 在整张卡里按名字找歌，结果按匹配度降序
/// @note 走开机建好的索引，不再每次遍历整卡；索引没就绪时 Ensure() 会补扫一次
void BoardMcpTool::SearchAudioFiles(SdCard& card, const std::string& keyword, std::vector<AudioMatch>& out, size_t limit)
{
    if (keyword.empty()) return;

    auto& index = SdMusicIndex::GetInstance();
    index.Ensure(card);
    for (const auto& hit : index.Search(keyword, limit)) {
        if (!hit.path.empty()) {
            out.push_back({hit.score, hit.name, card.FullPath(hit.path)});
        }
    }
}

/// @brief 把绝对路径收敛成相对挂载点的形式
/// （"/sdcard/儿歌/a.mp3" -> "/儿歌/a.mp3"）
std::string BoardMcpTool::ToRelative(const std::string& path)
{
    const std::string mount = SdCard::kMountPoint;
    if (path.compare(0, mount.size(), mount) != 0) {
        return path;
    }
    std::string rel = path.substr(mount.size());
    return rel.empty() ? "/" : rel;
}

/// @brief 删除空白字符
std::string BoardMcpTool::TrimSpace(const std::string& s)
{
    const size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return "";
    }
    const size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

// ---- self.sdcard.list ----

ToolResult BoardMcpTool::HandleSdCardList(const PropertyList& properties)
{
    if (!sd_card_.IsMounted()) {
        return std::unexpected("TF card is not mounted");
    }

    const std::string path = properties["path"].value<std::string>();
    const int index = properties["index"].value<int>();

    if (!sd_card_.Exists(path)) {
        return std::unexpected("No such directory on the TF card: " + path);
    }

    // 一次最多 4 KB
    std::string entries_json;
    size_t count = 0;
    const bool more = sd_card_.ListDir(path, entries_json, kReadBufferSize, count, static_cast<size_t>(index));

    CJsonUniquePtr result(cJSON_CreateObject());
    if (result == nullptr) {
        return std::unexpected("Out of memory");
    }
    cJSON_AddStringToObject(result.get(), "path", path.c_str());
    cJSON_AddBoolToObject(result.get(), "more", more);
    if (more) {
        cJSON_AddNumberToObject(result.get(), "next", static_cast<double>(index) + static_cast<double>(count));
    }

    // ListDir 只给出裸文件名，模型拿去直接调 play 会解析到错误的目录。
    // 这里补成相对挂载点的完整路径（"/music/a.mp3"），条目可直接回填给 play。
    const std::string mount = SdCard::kMountPoint;
    std::string rel_dir = sd_card_.FullPath(path);
    if (rel_dir.compare(0, mount.size(), mount) == 0) {
        rel_dir.erase(0, mount.size());
    }
    while (!rel_dir.empty() && rel_dir.back() == '/') {
        rel_dir.pop_back();
    }

    CJsonUniquePtr entries(cJSON_Parse(entries_json.c_str()));
    if (entries != nullptr) {
        cJSON* item = nullptr;
        CJsonUniquePtr filtered(cJSON_CreateArray());
        size_t kept = 0;
        cJSON_ArrayForEach (item, entries.get()) {
            if (!cJSON_IsString(item) || item->valuestring == nullptr) {
                continue;
            }
            const std::string name = item->valuestring;
            // 索引文件是固件自己写的，别让模型看见
            if (name == SdMusicIndex::kIndexName || name == SdMusicIndex::kRootIndexName) {
                continue;
            }
            const std::string joined = rel_dir + "/" + name;
            if (filtered != nullptr) {
                cJSON_AddItemToArray(filtered.get(), cJSON_CreateString(joined.c_str()));
            }
            ++kept;
        }
        cJSON_AddNumberToObject(result.get(), "count", static_cast<double>(kept));
        if (filtered != nullptr) {
            cJSON_AddItemToObject(result.get(), "entries", filtered.release());
        }
    }

    // 根目录顺带把音乐类别报出来 —— 这是"有哪些音乐"的唯一入口，
    // 类别名和问句都由固件拼好，模型不用自己念目录名（容易念错，
    // 也容易把几十首歌名当类别念出来）。
    if (rel_dir.empty() || rel_dir == "/") {
        auto& index = SdMusicIndex::GetInstance();
        index.Ensure(sd_card_);
        const auto cats = index.List();

        CJsonUniquePtr arr(cJSON_CreateArray());
        std::string say;
        if (cats.empty()) {
            say = "卡里还没有音乐文件。";
        } else {
            std::vector<std::string> labels;
            const size_t shown = std::min<size_t>(cats.size(), 6);
            for (size_t i = 0; i < cats.size(); ++i) {
                cJSON* one = cJSON_CreateObject();
                if (one != nullptr && arr != nullptr) {
                    cJSON_AddStringToObject(one, "name", cats[i].name.c_str());
                    cJSON_AddStringToObject(one, "path", cats[i].path.c_str());
                    cJSON_AddNumberToObject(one, "songs", static_cast<double>(cats[i].songs));
                    cJSON_AddItemToArray(arr.get(), one);
                }
                if (i < shown) {
                    labels.push_back(cats[i].name);
                }
            }
            say = "卡里有";
            for (size_t i = 0; i < labels.size(); ++i) {
                if (i > 0) {
                    say += "、";
                }
                say += labels[i];
            }
            if (cats.size() > shown) {
                say += "等";
            }
            say += "，你想听哪一类？";
        }
        if (arr != nullptr) {
            cJSON_AddItemToObject(result.get(), "categories", arr.release());
        }
        cJSON_AddStringToObject(result.get(), "say", say.c_str());
    }
    return result.release();
}
