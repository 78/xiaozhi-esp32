#include "board_mcp_tool.h"

#include <esp_log.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "sd_audio_player.h"
#include "sd_card.h"
#include "sd_music_index.h"

static const char* TAG = "BoardMcpTool";

// ---- self.sdcard.play ----

ToolResult BoardMcpTool::HandleSdCardPlay(const PropertyList& properties)
{
    if (!sd_card_.IsMounted()) {
        return std::unexpected("TF card is not mounted");
    }
    const std::string raw = properties["path"].value<std::string>();
    const std::string category = TrimSpace(properties["category"].value<std::string>());
    const int want_count = properties["count"].value<int>();
    const bool shuffle = properties["shuffle"].value<bool>();
    const bool loop = properties["loop"].value<bool>();
    const bool append = properties["append"].value<bool>();

    // 诊断用：判断"点第二首歌时旧歌还在响"是没进工具，还是被当成追加了
    ESP_LOGI(TAG, "play: path=\"%s\" category=\"%s\" append=%d count=%d playing=%d", raw.c_str(),
             category.c_str(), append ? 1 : 0, want_count, sd_audio_.IsPlaying() ? 1 : 0);

    // 用户什么都没指定（"放点音乐"）时，下面会填上随机挑中的类别名
    std::string picked_category;

    std::vector<std::string> files;
    std::vector<std::string> candidates;
    std::string first_missing;

    // category 是索引里的类别名，直接取整类文件；不要再拿它当路径或歌名去猜
    if (!category.empty()) {
        auto& index = SdMusicIndex::GetInstance();
        index.Ensure(sd_card_);
        files = index.FilesOf(category);
        if (files.empty()) {
            std::string names;
            for (const auto& c : index.List()) {
                if (!names.empty()) {
                    names += "、";
                }
                names += c.name;
            }
            return std::unexpected(
                "No such category: " + category +
                (names.empty() ? std::string() : (". Available categories: " + names)));
        }
    }

    // 模型偶尔会用中文顿号/逗号分隔多首歌，先统一成 ASCII 逗号再切分
    std::string split_source = raw;
    for (const char* sep : {"、", "，", "；"}) {
        const size_t n = std::strlen(sep);
        size_t pos = 0;
        while ((pos = split_source.find(sep, pos)) != std::string::npos) {
            split_source.replace(pos, n, ",");
            ++pos;
        }
    }

    std::vector<std::string> tokens;
    size_t start = 0;
    while (start <= split_source.size()) {
        const size_t sep = split_source.find_first_of(",;\n", start);
        const auto one = TrimSpace(
            split_source.substr(start, sep == std::string::npos ? std::string::npos : sep - start));
        if (!one.empty()) {
            tokens.push_back(one);
        }
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }
    if (tokens.empty() && files.empty()) {
        // 只说了"放点音乐"：随机挑一类，整类打乱后从头放到尾。
        // 原来这里有独立的 self.sdcard.music 工具，合并进来后少一个
        // 工具，模型也不会在"放歌"这个意图上选错。
        auto& index = SdMusicIndex::GetInstance();
        index.Ensure(sd_card_);
        SdMusicIndex::Category picked;
        if (!index.PickRandom(&picked)) {
            CJsonUniquePtr result(cJSON_CreateObject());
            if (result == nullptr) {
                return std::unexpected("Out of memory");
            }
            cJSON_AddStringToObject(result.get(), "say", "卡里还没有音乐文件。");
            cJSON_AddStringToObject(result.get(), "next", "Tell the user the card has no music.");
            return result.release();
        }
        picked_category = picked.name;
        files = std::move(picked.files);
    }

    std::string ambiguous_query;
    for (const auto& token : tokens) {
        const std::string resolved = sd_card_.FullPath(token);
        if (sd_card_.Exists(resolved)) {
            if (IsDirectoryPath(resolved)) {
                CollectAudioFiles(sd_card_, resolved, files);
            } else {
                files.push_back(resolved);
            }
            continue;
        }

        // 不是路径，就当成歌名去整卡模糊匹配：
        std::vector<AudioMatch> hits;
        SearchAudioFiles(sd_card_, token, hits);
        if (!hits.empty()) {
            // 精确/强命中（歌名完全一致、前缀命中且分数明显高于第二候选）直接播第一首，
            // 不再因为存在"晴天娃娃"之类次候选就反问用户。
            const bool clear_winner = hits.size() == 1 ||
                (hits[0].score >= 500 && hits[0].score > hits[1].score);
            ESP_LOGI(TAG, "play match: query=\"%s\" hits=%u top_score=%d winner=%d top_name=\"%s\"",
                     token.c_str(), static_cast<unsigned>(hits.size()), hits[0].score,
                     clear_winner ? 1 : 0, hits[0].name.c_str());
            for (size_t i = 0; i < hits.size(); ++i) {
                ESP_LOGI(TAG, "  candidate[%u] score=%d name=\"%s\" path=\"%s\"",
                         static_cast<unsigned>(i), hits[i].score,
                         hits[i].name.c_str(), ToRelative(hits[i].path).c_str());
            }
            if (clear_winner) {
                files.push_back(hits.front().path);
            } else {
                if (ambiguous_query.empty()) {
                    ambiguous_query = token;
                }
                for (const auto& hit : hits) {
                    candidates.push_back(ToRelative(hit.path));
                }
            }
        } else if (first_missing.empty()) {
            first_missing = token;
        }
    }

    // 名字撞车了：把候选丢回给模型
    if (files.empty() && !candidates.empty()) {
        CJsonUniquePtr result(cJSON_CreateObject());
        if (result == nullptr) {
            return std::unexpected("Out of memory");
        }
        cJSON_AddBoolToObject(result.get(), "need_choice", true);
        cJSON_AddStringToObject(result.get(), "query",
                                (ambiguous_query.empty() ? raw : ambiguous_query).c_str());
        cJSON_AddNumberToObject(result.get(), "matched", static_cast<double>(candidates.size()));
        cJSON_AddStringToObject(result.get(), "say",
                                "Ask the user which one they want, then call "
                                "self.sdcard.play again with that path.");
        CJsonUniquePtr arr(cJSON_CreateArray());
        if (arr != nullptr) {
            for (const auto& c : candidates) {
                cJSON_AddItemToArray(arr.get(), cJSON_CreateString(c.c_str()));
            }
            cJSON_AddItemToObject(result.get(), "candidates", arr.release());
        }
        return result.release();
    }

    if (files.empty()) {
        if (!first_missing.empty()) {
            return std::unexpected("No such song on the TF card: " + first_missing);
        }
        return std::unexpected("No playable audio file found in: " + raw);
    }
    if (files.size() > kMaxQueueFiles)
        files.resize(kMaxQueueFiles);
    // 先洗牌再截断：反过来的话 count 拿到的永远是
    if (shuffle)
        ShuffleFiles(files);
    if (want_count > 0 && static_cast<size_t>(want_count) < files.size()) {
        files.resize(static_cast<size_t>(want_count));
    }

    const size_t queued = files.size();
    std::string first = files.front();
    if (!sd_audio_.PlayQueue(std::move(files), loop, append, shuffle)) {
        return std::unexpected("Failed to start playback: " + first);
    }

    CJsonUniquePtr result(cJSON_CreateObject());
    if (result == nullptr)
        return std::unexpected("Out of memory");
    cJSON_AddNumberToObject(result.get(), "queued", static_cast<double>(queued));
    cJSON_AddBoolToObject(result.get(), "shuffle", shuffle);
    cJSON_AddBoolToObject(result.get(), "loop", loop);
    cJSON_AddBoolToObject(result.get(), "append", append);
    cJSON_AddStringToObject(result.get(), "state", "playing");
    // 给一句可直接念的话：模型不用自己组织，也就不会编出
    // "那我先休息了/再见" 这类收尾，这一段正是用户听到的"多余 TTS"
    const std::string say =
        !picked_category.empty()
            ? ("好，给你放" + picked_category + "，一共 " + std::to_string(queued) + " 首。")
            : (category.empty() ? std::string("好，这就放。") : ("好，放" + category + "。"));
    cJSON_AddStringToObject(result.get(), "say", say.c_str());
    if (!picked_category.empty()) {
        cJSON_AddStringToObject(result.get(), "category", picked_category.c_str());
    }
    if (!category.empty()) {
        cJSON_AddStringToObject(result.get(), "category", category.c_str());
    }
    if (!first_missing.empty()) {
        cJSON_AddStringToObject(result.get(), "skipped", first_missing.c_str());
    }
    return result.release();
}
