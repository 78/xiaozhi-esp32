#include "board_mcp_tool.h"

#include <esp_log.h>

#include <string>
#include <utility>

static const char* TAG = "BoardMcpTool";

// ---- 按关键词搜索诗句（/api/search）----

/// @brief 解析 /api/search 响应：前几首拼成编号列表，每首最多展示前两句
ToolResult BoardMcpTool::FormatPoemSearch(const std::string& body)
{
    CJsonUniquePtr root(cJSON_Parse(body.c_str()));
    if (root == nullptr) {
        return std::unexpected("古诗搜索接口返回的内容无法解析");
    }
    const cJSON* data = cJSON_GetObjectItemCaseSensitive(root.get(), "data");
    if (!cJSON_IsArray(data)) {
        return std::unexpected("没有找到包含该关键词的诗句，请换个关键词再试");
    }

    std::string text;
    int count = 0;
    const cJSON* poem = nullptr;
    cJSON_ArrayForEach(poem, data) {
        if (count >= kPoemSearchPageSize) {
            break;
        }
        auto formatted = FormatPoem(poem, /*max_lines=*/2);
        if (!formatted) {
            continue;
        }
        if (count > 0) {
            text.push_back('\n');
        }
        ++count;
        text += std::to_string(count);
        text += ". ";
        text += *formatted;
    }
    if (text.empty()) {
        return std::unexpected("没有找到包含该关键词的诗句，请换个关键词再试");
    }
    ESP_LOGI(TAG, "poem search hits: %d", count);
    return text;
}

void BoardMcpTool::HandlePoemSearch(const PropertyList& properties, ToolDone done)
{
    const std::string query = TrimSpace(properties["query"].value<std::string>());
    if (query.empty()) {
        done(std::unexpected("搜索关键词不能为空"));
        return;
    }
    std::string url = std::string(kPoemApiBase) + kPoemSearchPath + "?lang=zh-Hans&pageSize=" +
                      std::to_string(kPoemSearchPageSize);
    AppendQueryParam(url, "q", query);
    ESP_LOGI(TAG, "poem search: %s", url.c_str());
    FetchPoemJson(url, kPoemSearchMaxResponseBytes, std::move(done),
                  [](const std::string& body) {
                      return FormatPoemSearch(body);
                  });
}
