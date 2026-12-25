#include "board_mcp_tool.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "board.h"
#include "web_search_format.h"

static const char* TAG = "BoardMcpTool";

namespace {
// 后台任务上下文：堆分配，由任务函数 unique_ptr 接管，生命周期与请求一致
struct PoemFetchContext {
    std::string url;
    size_t max_bytes;
    int timeout_ms;
    std::function<ToolResult(const std::string&)> parse;
    ToolDone done;
};

// 同步 HTTP + mbedTLS 握手 + 证书包解析 + cJSON 解析栈开销较大，给足 12KB
constexpr uint32_t kPoemTaskStackSize = 12288;

// 在后台任务里执行同步 HTTP，避免阻塞 Application 主循环
ToolResult RunPoemFetch(const std::string& url, size_t max_bytes, int timeout_ms,
                        std::function<ToolResult(const std::string&)>& parse) {
    auto network = Board::GetInstance().GetNetwork();
    auto http = network ? network->CreateHttp(0) : nullptr;
    if (!http) {
        ESP_LOGE(TAG, "poem fetch: network unavailable");
        return std::unexpected("网络不可用");
    }
    http->SetTimeout(timeout_ms);
    if (auto opened = http->Open("GET", url); !opened) {
        ESP_LOGE(TAG, "poem fetch: open failed: %s", opened.error().ToString().c_str());
        return std::unexpected("古诗请求发起失败: " + opened.error().ToString());
    }
    auto status = http->GetStatusCode();
    if (!status) {
        http->Close();
        ESP_LOGE(TAG, "poem fetch: status failed: %s", status.error().ToString().c_str());
        return std::unexpected("读取古诗响应状态失败: " + status.error().ToString());
    }
    if (*status != 200) {
        http->Close();
        ESP_LOGE(TAG, "poem fetch: HTTP %d", *status);
        return std::unexpected("古诗接口返回 HTTP " + std::to_string(*status));
    }
    auto body = ReadBounded(*http, max_bytes);
    http->Close();
    if (!body) {
        ESP_LOGE(TAG, "poem fetch: read failed: %s", body.error().c_str());
        return std::unexpected(body.error());
    }
    ESP_LOGI(TAG, "poem fetch: %u bytes", static_cast<unsigned>(body->size()));
    return parse(*body);
}
}  // namespace

// ---- 古诗接口 helper（poetry.palemoky.com，main 同步 HTTP 接口）----
//
// 接入的接口：
//   随机一首：GET /api/poems/random?lang=zh-Hans[&author=&dynasty=&type=&char=]
//     返回 {"data": {poem} | null}，data 为 null 表示没有匹配的诗
//   搜索：    GET /api/search?lang=zh-Hans&pageSize=3&q=...
//     返回 {"data": [{poem}, ...], "pagination": {...}}，pageSize 可缩小响应体
// 其中 poem 形如：
//   {"title":"...","content":["句1","句2"],
//    "author":{"name":"李白"},"dynasty":{"name":"唐"},"type":{"name":"五言律诗"}}
//
// 其余接口不作为 MCP 工具接入：
//   /api/authors   全量 1.3 万作者，设备拉不动；作者名直接作为 author 参数传即可
//   /api/dynasties、/api/types 是静态字典，合法值写进工具描述，省一次请求
//   /health、/api/stats 是运维接口，对语音工具没有意义

/// @brief 按 RFC 3986 编码查询参数值，只保留 unreserved 字符
std::string BoardMcpTool::UrlEncode(const std::string& value)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3);
    for (const char c : value) {
        const unsigned char u = static_cast<unsigned char>(c);
        const bool unreserved = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
                                (u >= '0' && u <= '9') || u == '-' || u == '_' || u == '.' ||
                                u == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(u));
        } else {
            out.push_back('%');
            out.push_back(kHex[u >> 4]);
            out.push_back(kHex[u & 0x0F]);
        }
    }
    return out;
}

/// @brief 追加一个非空查询参数（自动编码）；value 为空则忽略
void BoardMcpTool::AppendQueryParam(std::string& url, const char* name, const std::string& value)
{
    if (value.empty()) return;

    url.push_back('&');
    url += name;
    url.push_back('=');
    url += UrlEncode(value);
}

/// @brief 从接口 JSON 中取出字符串字段；缺失或类型不符返回空串
std::string BoardMcpTool::GetJsonString(const cJSON* parent, const char* name)
{
    if (parent == nullptr) {
        return {};
    }
    const cJSON* value = cJSON_GetObjectItemCaseSensitive(parent, name);
    if (cJSON_IsString(value) && value->valuestring != nullptr) {
        return value->valuestring;
    }
    return {};
}

/// @brief 把单首诗对象解析成「朝代·作者《题目》：句1句2」
/// @param max_lines 最多拼接几句，0 表示不限制；超出时在末尾加省略号
std::expected<std::string, std::string> BoardMcpTool::FormatPoem(const cJSON* poem, size_t max_lines)
{
    if (!cJSON_IsObject(poem)) {
        return std::unexpected("古诗接口返回的数据格式异常");
    }
    const std::string title = GetJsonString(poem, "title");
    const std::string author =
        GetJsonString(cJSON_GetObjectItemCaseSensitive(poem, "author"), "name");
    const std::string dynasty =
        GetJsonString(cJSON_GetObjectItemCaseSensitive(poem, "dynasty"), "name");
    const cJSON* lines = cJSON_GetObjectItemCaseSensitive(poem, "content");
    if (!cJSON_IsArray(lines)) {
        return std::unexpected("古诗接口未返回诗文内容");
    }

    std::string text;
    if (!dynasty.empty()) {
        text += dynasty + "·";
    }
    if (!author.empty()) {
        text += author;
    }
    if (!title.empty()) {
        text += "《" + title + "》";
    }
    if (!text.empty()) {
        text += "：";
    }

    size_t line_count = 0;
    bool truncated = false;
    const cJSON* line = nullptr;
    cJSON_ArrayForEach(line, lines) {
        if (!cJSON_IsString(line) || line->valuestring == nullptr) {
            continue;
        }
        if (max_lines > 0 && line_count >= max_lines) {
            truncated = true;
            break;
        }
        text += line->valuestring;
        ++line_count;
    }
    if (line_count == 0) {
        return std::unexpected("古诗接口返回的诗文为空");
    }
    if (truncated) {
        text += "……";
    }
    return text;
}

/// @brief 解析 /api/poems/random 响应
ToolResult BoardMcpTool::FormatRandomPoem(const std::string& body)
{
    CJsonUniquePtr root(cJSON_Parse(body.c_str()));
    if (root == nullptr) {
        return std::unexpected("古诗接口返回的内容无法解析");
    }
    const cJSON* data = cJSON_GetObjectItemCaseSensitive(root.get(), "data");
    if (data == nullptr || cJSON_IsNull(data)) {
        return std::unexpected("没有找到符合条件的古诗，请减少或放宽筛选条件后再试");
    }
    auto text = FormatPoem(data);
    if (!text) {
        return std::unexpected(text.error());
    }
    ESP_LOGI(TAG, "poem fetched: %u bytes", static_cast<unsigned>(text->size()));
    return *text;
}

/// @brief 后台任务入口：执行同步 HTTP，完成后通过 done 把结果交回（done 内部会派发到主任务）
void BoardMcpTool::PoemFetchTask(void* arg)
{
    std::unique_ptr<PoemFetchContext> ctx(static_cast<PoemFetchContext*>(arg));
    auto result = RunPoemFetch(ctx->url, ctx->max_bytes, ctx->timeout_ms, ctx->parse);
    auto done = std::move(ctx->done);
    done(std::move(result));
    vTaskDelete(nullptr);
}

/// @brief 起一个独立任务执行同步 GET 诗歌接口，解析交给 parse
/// @note 走 main 的同步 HTTP（Board::GetNetwork()->CreateHttp），但不在主任务上阻塞
void BoardMcpTool::FetchPoemJson(const std::string& url, size_t max_bytes, ToolDone done,
                                 std::function<ToolResult(const std::string&)> parse)
{
    auto ctx = std::make_unique<PoemFetchContext>();
    ctx->url = url;
    ctx->max_bytes = max_bytes;
    ctx->timeout_ms = kPoemTimeoutMs;
    ctx->parse = std::move(parse);
    ctx->done = std::move(done);

    if (xTaskCreate(PoemFetchTask, "poem_fetch", kPoemTaskStackSize, ctx.get(),
                    tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "poem fetch: failed to create task");
        auto failed = std::move(ctx->done);
        failed(std::unexpected("古诗请求任务创建失败"));
        return;
    }
    ctx.release();  // 任务接管
}

// ---- 获取一首古诗，可按作者/朝代/诗体/字筛选（/api/poems/random）----

void BoardMcpTool::HandlePoemRandom(const PropertyList& properties, ToolDone done)
{
    std::string url = std::string(kPoemApiBase) + kPoemRandomPath + "?lang=zh-Hans";
    AppendQueryParam(url, "author", TrimSpace(properties["author"].value<std::string>()));
    AppendQueryParam(url, "dynasty", TrimSpace(properties["dynasty"].value<std::string>()));
    AppendQueryParam(url, "type", TrimSpace(properties["type"].value<std::string>()));
    AppendQueryParam(url, "char", TrimSpace(properties["char"].value<std::string>()));
    ESP_LOGI(TAG, "poem random: %s", url.c_str());
    FetchPoemJson(url, kPoemMaxResponseBytes, std::move(done),
                  [](const std::string& body) { return FormatRandomPoem(body); });
}
