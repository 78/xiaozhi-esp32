#ifndef WEB_SEARCH_FORMAT_H_
#define WEB_SEARCH_FORMAT_H_

#include <cstddef>
#include <cstdlib>
#include <expected>
#include <string>
#include <string_view>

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

// Percent-encode a URL query component (RFC 3986): the unreserved characters
// pass through, every other byte, UTF-8 included, becomes %XX.
inline std::string UrlEncodeComponent(std::string_view text) {
    constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(text.size() * 3);
    for (const unsigned char c : text) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
                                c == '~';
        if (unreserved) {
            encoded.push_back(static_cast<char>(c));
        } else {
            encoded.push_back('%');
            encoded.push_back(kHex[c >> 4]);
            encoded.push_back(kHex[c & 0x0F]);
        }
    }
    return encoded;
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
// counts against max_bytes nor needs heap. A UTF-16 surrogate pair escape is
// kept or dropped as one unit, and a lone surrogate escape is dropped, so the
// kept body still parses.
template <typename HttpT>
std::expected<std::string, std::string> ReadJsonClipped(HttpT& http, size_t max_bytes,
                                                        size_t max_string_bytes) {
    std::string body;
    char buffer[1024];
    bool in_string = false;
    bool clipping = false;
    size_t kept = 0;
    // Escape sequence being read. It starts with a held high surrogate while
    // the next escape decides whether that surrogate has a pair.
    std::string escape;
    auto overflow = [&]() -> std::expected<std::string, std::string> {
        return std::unexpected("Response body exceeds " + std::to_string(max_bytes) + " bytes");
    };
    auto keep = [&](const std::string& text) {
        clipping = clipping || kept + text.size() > max_string_bytes;
        if (clipping) {
            return true;
        }
        if (body.size() + text.size() > max_bytes) {
            return false;
        }
        body += text;
        kept += text.size();
        return true;
    };
    auto escape_code = [&](size_t offset) {
        return static_cast<unsigned>(
            std::strtoul(escape.substr(offset + 2, 4).c_str(), nullptr, 16));
    };
    auto is_high = [](unsigned code) { return code >= 0xD800 && code <= 0xDBFF; };
    auto is_low = [](unsigned code) { return code >= 0xDC00 && code <= 0xDFFF; };
    while (true) {
        auto read = http.Read(buffer, sizeof(buffer));
        if (!read) {
            return std::unexpected("Failed to read response body: " + read.error().ToString());
        }
        if (*read == 0) {
            return body;
        }
        for (int i = 0; i < *read; i++) {
            const char c = buffer[i];
            const auto byte = static_cast<unsigned char>(c);
            if (!in_string) {
                in_string = c == '"';
                clipping = false;
                kept = 0;
                if (body.size() >= max_bytes) {
                    return overflow();
                }
                body.push_back(c);
                continue;
            }
            if (escape.size() == 6 && c != '\\') {
                escape.clear();
            } else if (!escape.empty() || c == '\\') {
                escape.push_back(c);
                while (escape.size() >= 2) {
                    if (escape[1] != 'u') {
                        if (!keep(escape)) {
                            return overflow();
                        }
                        escape.clear();
                    } else if (escape.size() < 6) {
                        break;
                    } else if (is_high(escape_code(0))) {
                        if (escape.size() < 12 && (escape.size() < 8 || escape[7] == 'u')) {
                            break;
                        }
                        if (escape.size() == 12 && is_low(escape_code(6))) {
                            if (!keep(escape)) {
                                return overflow();
                            }
                            escape.clear();
                        } else {
                            escape.erase(0, 6);
                        }
                    } else {
                        if (!is_low(escape_code(0)) && !keep(escape)) {
                            return overflow();
                        }
                        escape.clear();
                    }
                }
                continue;
            }
            if (c == '"') {
                in_string = false;
            } else if ((byte & 0xC0) != 0x80) {
                const size_t unit = byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
                clipping = clipping || kept + unit > max_string_bytes;
            }
            if (in_string && clipping) {
                continue;
            }
            if (body.size() >= max_bytes) {
                return overflow();
            }
            body.push_back(c);
            if (in_string) {
                kept++;
            }
        }
    }
}

// Format an optional answer and a result array as tool output text. Snippet
// and result truncation happen on UTF-8 character boundaries so the MCP reply
// always decodes. url_key and snippet_key name the fields of one result item.
inline std::string FormatSearchResultItems(cJSON* answer, cJSON* results, const char* url_key,
                                           const char* snippet_key, const std::string& query) {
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
            cJSON* url = cJSON_GetObjectItem(item, url_key);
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

inline std::string FormatSearchResultItems(cJSON* answer, cJSON* results, const char* snippet_key,
                                           const std::string& query) {
    return FormatSearchResultItems(answer, results, "url", snippet_key, query);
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

// Parse a SearchApi Google Light response and format its organic results. A
// search with no results answers HTTP 200 with an error message instead of
// organic_results; any other error message is reported as the tool error.
inline std::expected<std::string, std::string> FormatSearchApiSearchResults(
    const std::string& response_json, const std::string& query) {
    cJSON* resp_json = cJSON_Parse(response_json.c_str());
    if (!resp_json) {
        return std::unexpected("Failed to parse SearchApi response");
    }
    cJSON* results = cJSON_GetObjectItem(resp_json, "organic_results");
    cJSON* error = cJSON_GetObjectItem(resp_json, "error");
    if (!cJSON_IsArray(results) && cJSON_IsString(error) && error->valuestring &&
        std::string_view(error->valuestring).find("didn't return any results") ==
            std::string_view::npos) {
        std::string message = std::string("SearchApi error: ") + error->valuestring;
        cJSON_Delete(resp_json);
        return std::unexpected(std::move(message));
    }
    auto result = FormatSearchResultItems(nullptr, results, "link", "snippet", query);
    cJSON_Delete(resp_json);
    return result;
}

#endif  // WEB_SEARCH_FORMAT_H_
