#ifndef MCP_TOOLS_H
#define MCP_TOOLS_H

#include <esp_err.h>
#include <cstddef>
#include <string>

namespace McpTools {

inline constexpr std::size_t kTavilyApiKeyMaxLength = 128;
inline constexpr std::size_t kFirecrawlApiKeyMaxLength = 128;
inline constexpr std::size_t kSearchApiApiKeyMaxLength = 128;

bool HasTavilyApiKey();
esp_err_t SaveTavilyApiKey(const std::string& key);
bool HasFirecrawlApiKey();
esp_err_t SaveFirecrawlApiKey(const std::string& key);
bool HasSearchApiApiKey();
esp_err_t SaveSearchApiApiKey(const std::string& key);

}  // namespace McpTools

#endif  // MCP_TOOLS_H
