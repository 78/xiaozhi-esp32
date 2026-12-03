#ifndef WEB_SEARCH_FORMAT_H_
#define WEB_SEARCH_FORMAT_H_

#include <cstddef>
#include <expected>
#include <string>

#include "cJSON.h"

// Ceiling for the raw Tavily response body. Responses run ~7 KB for five
// results; the cap keeps a hostile or broken endpoint from exhausting the
// heap on boards without PSRAM.
inline constexpr size_t kMaxWebSearchResponseBytes = 16384;

// Longest string value ReadJsonClipped keeps. Firecrawl descriptions can hold
// whole pages of text, while the tool output only shows a short snippet.
inline constexpr size_t kMaxWebSearchStringBytes = 2048;

// Truncate to at most max_bytes without splitting a UTF-8 character: when the
// cut lands inside a multibyte sequence, the partial character is dropped.
inline std::string TruncateUtf8(std::string text, size_t max_bytes) {
    if (text.size() <= max_bytes) {
        return text;
    }
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    text.resize(cut);
    return text;
}

// Read the response body with a hard byte ceiling. Works for chunked
// responses without a Content-Length because it consumes the stream. Returns
// an error instead of the data when the ceiling is exceeded.
template <typename HttpT>
std::expected<std::string, std::string> ReadBounded(HttpT& http, size_t max_bytes) {
    std::string body;
    char buffer[1024];
    while (true) {
        auto read = http.Read(buffer, sizeof(buffer));
        if (!read) {
            return std::unexpected("Failed to read response body: " + read.error().ToString());
        }
        if (*read == 0) {
            return body;
        }
        if (body.size() + static_cast<size_t>(*read) > max_bytes) {
            return std::unexpected("Response body exceeds " + std::to_string(max_bytes) + " bytes");
        }
        body.append(buffer, static_cast<size_t>(*read));
    }
}

// Read a JSON response body like ReadBounded, but keep at most
// max_string_bytes of every string value. Long values are cut while streaming,
// on a UTF-8 character or escape sequence boundary, so long page text neither
// counts against max_bytes nor needs heap.
template <typename HttpT>
std::expected<std::string, std::string> ReadJsonClipped(HttpT& http, size_t max_bytes,
                                                        size_t max_string_bytes) {
    std::string body;
    char buffer[1024];
    bool in_string = false;
    bool clipping = false;
    bool after_backslash = false;
    size_t hex_left = 0;
    size_t kept = 0;
    while (true) {
        auto read = http.Read(buffer, sizeof(buffer));
        if (!read) {
            return std::unexpected("Failed to read response body: " + read.error().ToString());
        }
        if (*read == 0) {
            return body;
        }
        for (int i = 0; i < *read; i++) {
            const auto c = static_cast<unsigned char>(buffer[i]);
            if (!in_string) {
                in_string = c == '"';
                clipping = false;
                kept = 0;
            } else if (after_backslash) {
                after_backslash = false;
                hex_left = c == 'u' ? 4 : 0;
            } else if (hex_left > 0) {
                hex_left--;
            } else if (c == '"') {
                in_string = false;
            } else if ((c & 0xC0) != 0x80) {
                const size_t unit = c == '\\' ? 6 : c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                clipping = clipping || kept + unit > max_string_bytes;
                after_backslash = c == '\\';
            }
            if (in_string && clipping) {
                continue;
            }
            if (body.size() >= max_bytes) {
                return std::unexpected("Response body exceeds " + std::to_string(max_bytes) +
                                       " bytes");
            }
            body.push_back(static_cast<char>(c));
            if (in_string && c != '"') {
                kept++;
            }
        }
    }
}

// Format an optional answer and a result array as tool output text. Snippet
// and result truncation happen on UTF-8 character boundaries so the MCP reply
// always decodes.
inline std::string FormatSearchResultItems(cJSON* answer, cJSON* results, const char* snippet_key,
                                           const std::string& query) {
    constexpr size_t kSnippetMaxBytes = 300;
    constexpr size_t kResultMaxBytes = 5000;
    std::string result;

    if (cJSON_IsString(answer) && answer->valuestring) {
        result += "Answer: ";
        result += answer->valuestring;
        result += "\n\n";
    }
    if (cJSON_IsArray(results)) {
        int count = cJSON_GetArraySize(results);
        for (int i = 0; i < count; i++) {
            cJSON *item = cJSON_GetArrayItem(results, i);
            cJSON *title = cJSON_GetObjectItem(item, "title");
            cJSON *url = cJSON_GetObjectItem(item, "url");
            cJSON *content = cJSON_GetObjectItem(item, snippet_key);
            if (i > 0) result += "\n---\n";
            result += std::to_string(i + 1) + ". ";
            if (cJSON_IsString(title) && title->valuestring) {
                result += title->valuestring;
            }
            result += "\n";
            if (cJSON_IsString(url) && url->valuestring) {
                result += "   URL: ";
                result += url->valuestring;
                result += "\n";
            }
            if (cJSON_IsString(content) && content->valuestring) {
                result += "   ";
                std::string content_str = content->valuestring;
                std::string clipped = TruncateUtf8(content_str, kSnippetMaxBytes);
                if (clipped.size() < content_str.size()) {
                    clipped += "...";
                }
                result += clipped;
                result += "\n";
            }
        }
    }

    if (result.empty()) {
        result = "No results found for: " + query;
    }
    if (result.length() > kResultMaxBytes) {
        result = TruncateUtf8(result, kResultMaxBytes);
        result += "\n... (truncated)";
    }
    return result;
}

// Parse a Tavily search response and format it as tool output text.
inline std::expected<std::string, std::string> FormatWebSearchResults(
    const std::string& response_json, const std::string& query) {
    cJSON* resp_json = cJSON_Parse(response_json.c_str());
    if (!resp_json) {
        return std::unexpected("Failed to parse Tavily response");
    }
    auto result =
        FormatSearchResultItems(cJSON_GetObjectItem(resp_json, "answer"),
                                cJSON_GetObjectItem(resp_json, "results"), "content", query);
    cJSON_Delete(resp_json);
    return result;
}

// Parse a Firecrawl /v2/search response and format its web results.
inline std::expected<std::string, std::string> FormatFirecrawlSearchResults(
    const std::string& response_json, const std::string& query) {
    cJSON* resp_json = cJSON_Parse(response_json.c_str());
    if (!resp_json) {
        return std::unexpected("Failed to parse Firecrawl response");
    }
    cJSON* data = cJSON_GetObjectItem(resp_json, "data");
    auto result =
        FormatSearchResultItems(nullptr, cJSON_GetObjectItem(data, "web"), "description", query);
    cJSON_Delete(resp_json);
    return result;
}

#endif  // WEB_SEARCH_FORMAT_H_
