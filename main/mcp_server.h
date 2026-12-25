#ifndef MCP_SERVER_H
#define MCP_SERVER_H

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include <esp_system.h>
#include <cJSON.h>
#include <mbedtls/base64.h>

#include "cjson_utils.h"

class ImageContent {
private:
    std::string encoded_data_;
    std::string mime_type_;

    static std::string Base64Encode(const std::string& data) {
        size_t dlen = 0, olen = 0;
        mbedtls_base64_encode((unsigned char*)nullptr, 0, &dlen, (const unsigned char*)data.data(),
                              data.size());
        std::string result(dlen, 0);
        mbedtls_base64_encode((unsigned char*)result.data(), result.size(), &olen,
                              (const unsigned char*)data.data(), data.size());
        return result;
    }

public:
    ImageContent(const std::string& mime_type, const std::string& data) {
        mime_type_ = mime_type;
        // base64 encode data
        encoded_data_ = Base64Encode(data);
    }

    CJsonUniquePtr to_json_value() const {
        CJsonUniquePtr json(cJSON_CreateObject());
        if (json != nullptr) {
            cJSON_AddStringToObject(json.get(), "type", "image");
            cJSON_AddStringToObject(json.get(), "mimeType", mime_type_.c_str());
            cJSON_AddStringToObject(json.get(), "data", encoded_data_.c_str());
        }
        return json;
    }

    std::string to_json() const {
        auto json = to_json_value();
        CJsonStringUniquePtr json_str(json ? cJSON_PrintUnformatted(json.get()) : nullptr);
        return json_str != nullptr ? std::string(json_str.get()) : std::string();
    }
};

class PropertyList;

// Owned by one request, including while its tool waits in Application::Schedule().
struct McpRequestContext {
    struct VisionConfig {
        std::string url;
        std::string token;
    };
    std::string id_json;
    bool modern = false;
    std::optional<VisionConfig> vision;
};

// Pointer alternatives transfer ownership to McpTool::Call.
using ReturnValue = std::variant<bool, int, std::string, cJSON*, ImageContent*>;
using ToolResult = std::expected<ReturnValue, std::string>;
using ToolCallback = std::function<ToolResult(const PropertyList&)>;
using ContextToolCallback = ToolResult (*)(const PropertyList&, const McpRequestContext&);

// 异步工具：CallAsync 立即返回，IO 完成后通过 done 交回结果。
// done 由工具在任意线程触发，McpServer 会将其派发回主任务再回复。
using ToolDone = std::function<void(ToolResult)>;
using AsyncToolCallback =
    std::function<void(const PropertyList&, const McpRequestContext&, ToolDone)>;

// kPropertyTypeNumber is a JSON Schema "number": any finite value, read with value<double>().
enum PropertyType {
    kPropertyTypeBoolean,
    kPropertyTypeInteger,
    kPropertyTypeString,
    kPropertyTypeNumber
};

using PropertyValue = std::variant<bool, int, double, std::string>;

class Property {
private:
    std::string name_;
    PropertyType type_;
    PropertyValue value_;
    bool has_default_value_;
    std::optional<int> min_value_;  // 新增：整数最小值
    std::optional<int> max_value_;  // 新增：整数最大值
    std::optional<double> number_min_value_;
    std::optional<double> number_max_value_;
    std::optional<size_t> max_length_;

    // The shortest decimal text that reads back as exactly `value`. cJSON's own
    // number printer may round to 15 digits, which changes values such as
    // 0.1 + 0.2, so number schemas write their bounds with this instead.
    static std::string FormatNumber(double value) {
        char buffer[32];
        for (int precision = 1; precision <= 17; ++precision) {
            snprintf(buffer, sizeof(buffer), "%.*g", precision, value);
            if (strtod(buffer, nullptr) == value) {
                break;
            }
        }
        return buffer;
    }

    static void AddNumberToObject(cJSON* object, const char* name, double value) {
        cJSON_AddRawToObject(object, name, FormatNumber(value).c_str());
    }

    // A number property accepts an integer as the same double.
    PropertyValue Normalize(const PropertyValue& value) const {
        if (type_ == kPropertyTypeNumber && std::holds_alternative<int>(value)) {
            return static_cast<double>(std::get<int>(value));
        }
        return value;
    }

    template <typename T>
    static constexpr bool kIsNumeric = std::is_arithmetic_v<T> && !std::is_same_v<T, bool>;

    void InitNumberRange(double min_value, double max_value) {
        if (type_ != kPropertyTypeNumber) {
            esp_system_abort("MCP number range is only valid for number properties");
        }
        if (!std::isfinite(min_value) || !std::isfinite(max_value) || min_value > max_value) {
            esp_system_abort("MCP number property range is invalid");
        }
        number_min_value_ = min_value;
        number_max_value_ = max_value;
    }

public:
    // Required field constructor
    Property(const std::string& name, PropertyType type)
        : name_(name), type_(type), has_default_value_(false) {}

    // Optional field constructor with default value
    template <typename T>
    Property(const std::string& name, PropertyType type, const T& default_value)
        : name_(name), type_(type), has_default_value_(true) {
        if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
            if (type == kPropertyTypeNumber) {
                if (!std::isfinite(static_cast<double>(default_value))) {
                    esp_system_abort("MCP number property default value is not finite");
                }
                value_ = static_cast<double>(default_value);
                return;
            }
        }
        value_ = default_value;
    }

    // Number ranges. Any mix of integer and floating-point literals works, such
    // as (0, 0.5) or (0.5, 0, 1); all-integer arguments use the constructors below.
    template <typename Min, typename Max>
        requires(kIsNumeric<Min> && kIsNumeric<Max> &&
                 (std::is_floating_point_v<Min> || std::is_floating_point_v<Max>))
    Property(const std::string& name, PropertyType type, Min min_value, Max max_value)
        : name_(name), type_(type), has_default_value_(false) {
        InitNumberRange(static_cast<double>(min_value), static_cast<double>(max_value));
    }

    template <typename Default, typename Min, typename Max>
        requires(kIsNumeric<Default> && kIsNumeric<Min> && kIsNumeric<Max> &&
                 (std::is_floating_point_v<Default> || std::is_floating_point_v<Min> ||
                  std::is_floating_point_v<Max>))
    Property(const std::string& name, PropertyType type, Default default_value, Min min_value,
             Max max_value)
        : name_(name), type_(type), has_default_value_(true) {
        InitNumberRange(static_cast<double>(min_value), static_cast<double>(max_value));
        double value = static_cast<double>(default_value);
        if (!std::isfinite(value) || value < *number_min_value_ || value > *number_max_value_) {
            esp_system_abort("MCP property default value is outside its declared range");
        }
        value_ = value;
    }

    Property(const std::string& name, PropertyType type, int min_value, int max_value)
        : name_(name),
          type_(type),
          has_default_value_(false),
          min_value_(min_value),
          max_value_(max_value) {
        if (type == kPropertyTypeNumber) {
            min_value_.reset();
            max_value_.reset();
            InitNumberRange(min_value, max_value);
        } else if (type != kPropertyTypeInteger) {
            esp_system_abort("MCP property range is only valid for integer properties");
        }
    }

    Property(const std::string& name, PropertyType type, int default_value, int min_value,
             int max_value)
        : name_(name),
          type_(type),
          has_default_value_(true),
          min_value_(min_value),
          max_value_(max_value) {
        if (type == kPropertyTypeNumber) {
            min_value_.reset();
            max_value_.reset();
            InitNumberRange(min_value, max_value);
        } else if (type != kPropertyTypeInteger) {
            esp_system_abort("MCP property range is only valid for integer properties");
        }
        if (default_value < min_value || default_value > max_value) {
            esp_system_abort("MCP property default value is outside its declared range");
        }
        if (type == kPropertyTypeNumber) {
            value_ = static_cast<double>(default_value);
        } else {
            value_ = default_value;
        }
    }

    // Set max_length for string properties (builder pattern)
    Property& SetMaxLength(size_t max_length) {
        if (type_ != kPropertyTypeString) {
            esp_system_abort("Max length only applies to string properties");
        }
        max_length_ = max_length;
        return *this;
    }

    inline const std::string& name() const { return name_; }
    inline PropertyType type() const { return type_; }
    inline bool has_default_value() const { return has_default_value_; }
    inline bool has_range() const {
        return (min_value_.has_value() && max_value_.has_value()) ||
               (number_min_value_.has_value() && number_max_value_.has_value());
    }
    // Integer property bounds.
    inline int min_value() const { return min_value_.value_or(0); }
    inline int max_value() const { return max_value_.value_or(0); }
    // Number property bounds.
    inline double number_min_value() const { return number_min_value_.value_or(0.0); }
    inline double number_max_value() const { return number_max_value_.value_or(0.0); }

    inline bool has_max_length() const { return max_length_.has_value(); }
    inline size_t max_length() const { return max_length_.value_or(0); }

    template <typename T>
    inline const T& value() const {
        auto value = std::get_if<T>(&value_);
        if (value == nullptr) {
            esp_system_abort("MCP property value type does not match its declaration");
        }
        return *value;
    }

    // Validate a value against this property's constraints without setting it.
    // Returns empty string on success, or an error message on failure.
    std::string Validate(const PropertyValue& value) const {
        const PropertyValue val = Normalize(value);
        if (type_ == kPropertyTypeInteger && std::holds_alternative<int>(val)) {
            int v = std::get<int>(val);
            if (min_value_.has_value() && v < min_value_.value()) {
                return "Property '" + name_ + "': value " + std::to_string(v) +
                       " is below minimum " + std::to_string(min_value_.value());
            }
            if (max_value_.has_value() && v > max_value_.value()) {
                return "Property '" + name_ + "': value " + std::to_string(v) +
                       " exceeds maximum " + std::to_string(max_value_.value());
            }
        } else if (type_ == kPropertyTypeNumber && std::holds_alternative<double>(val)) {
            double v = std::get<double>(val);
            if (!std::isfinite(v)) {
                return "Property '" + name_ + "': value must be a finite number";
            }
            if (number_min_value_.has_value() && v < number_min_value_.value()) {
                return "Property '" + name_ + "': value " + FormatNumber(v) + " is below minimum " +
                       FormatNumber(number_min_value_.value());
            }
            if (number_max_value_.has_value() && v > number_max_value_.value()) {
                return "Property '" + name_ + "': value " + FormatNumber(v) + " exceeds maximum " +
                       FormatNumber(number_max_value_.value());
            }
        } else if (type_ == kPropertyTypeString && std::holds_alternative<std::string>(val)) {
            const auto& s = std::get<std::string>(val);
            if (max_length_.has_value() && s.size() > max_length_.value()) {
                return "Property '" + name_ + "': string length " + std::to_string(s.size()) +
                       " exceeds maximum " + std::to_string(max_length_.value());
            }
        }
        return "";
    }

    template <typename T>
    inline std::expected<void, std::string> set_value(const T& value) {
        const PropertyValue normalized = Normalize(value);
        auto error = Validate(normalized);
        if (!error.empty()) {
            return std::unexpected(std::move(error));
        }
        value_ = normalized;
        return {};
    }

    // The property's JSON Schema. Kept as a cJSON tree up to the final print,
    // because parsing printed JSON again would round the number bounds.
    CJsonUniquePtr to_cjson() const {
        CJsonUniquePtr json(cJSON_CreateObject());
        if (json == nullptr) {
            return nullptr;
        }

        if (type_ == kPropertyTypeBoolean) {
            cJSON_AddStringToObject(json.get(), "type", "boolean");
            if (has_default_value_) {
                cJSON_AddBoolToObject(json.get(), "default", value<bool>());
            }
        } else if (type_ == kPropertyTypeInteger) {
            cJSON_AddStringToObject(json.get(), "type", "integer");
            if (has_default_value_) {
                cJSON_AddNumberToObject(json.get(), "default", value<int>());
            }
            if (min_value_.has_value()) {
                cJSON_AddNumberToObject(json.get(), "minimum", min_value_.value());
            }
            if (max_value_.has_value()) {
                cJSON_AddNumberToObject(json.get(), "maximum", max_value_.value());
            }
        } else if (type_ == kPropertyTypeNumber) {
            cJSON_AddStringToObject(json.get(), "type", "number");
            if (has_default_value_) {
                AddNumberToObject(json.get(), "default", value<double>());
            }
            if (number_min_value_.has_value()) {
                AddNumberToObject(json.get(), "minimum", number_min_value_.value());
            }
            if (number_max_value_.has_value()) {
                AddNumberToObject(json.get(), "maximum", number_max_value_.value());
            }
        } else if (type_ == kPropertyTypeString) {
            cJSON_AddStringToObject(json.get(), "type", "string");
            if (has_default_value_) {
                cJSON_AddStringToObject(json.get(), "default", value<std::string>().c_str());
            }
            if (max_length_.has_value()) {
                cJSON_AddNumberToObject(json.get(), "maxLength", max_length_.value());
            }
        }
        return json;
    }

    std::string to_json() const {
        CJsonUniquePtr json = to_cjson();
        CJsonStringUniquePtr json_str(json != nullptr ? cJSON_PrintUnformatted(json.get())
                                                      : nullptr);
        return json_str != nullptr ? std::string(json_str.get()) : std::string();
    }
};

class PropertyList {
private:
    std::vector<Property> properties_;

public:
    PropertyList() = default;
    PropertyList(const std::vector<Property>& properties) : properties_(properties) {}
    void AddProperty(const Property& property) { properties_.push_back(property); }

    const Property& operator[](const std::string& name) const {
        for (const auto& property : properties_) {
            if (property.name() == name) {
                return property;
            }
        }
        esp_system_abort("MCP property lookup failed because the property was not declared");
    }

    auto begin() { return properties_.begin(); }
    auto end() { return properties_.end(); }

    std::vector<std::string> GetRequired() const {
        std::vector<std::string> required;
        for (auto& property : properties_) {
            if (!property.has_default_value()) {
                required.push_back(property.name());
            }
        }
        return required;
    }

    CJsonUniquePtr to_cjson() const {
        CJsonUniquePtr json(cJSON_CreateObject());
        if (json == nullptr) {
            return nullptr;
        }

        for (const auto& property : properties_) {
            CJsonUniquePtr prop_json = property.to_cjson();
            if (prop_json != nullptr &&
                cJSON_AddItemToObject(json.get(), property.name().c_str(), prop_json.get())) {
                prop_json.release();
            }
        }
        return json;
    }

    std::string to_json() const {
        CJsonUniquePtr json = to_cjson();
        CJsonStringUniquePtr json_str(json != nullptr ? cJSON_PrintUnformatted(json.get())
                                                      : nullptr);
        return json_str != nullptr ? std::string(json_str.get()) : std::string();
    }
};

class McpTool {
private:
    std::string name_;
    std::string description_;
    PropertyList properties_;
    ToolCallback callback_;
    ContextToolCallback context_callback_ = nullptr;
    AsyncToolCallback async_callback_;
    bool user_only_ = false;

public:
    McpTool(const std::string& name, const std::string& description, const PropertyList& properties,
            ToolCallback callback)
        : name_(name), description_(description), properties_(properties), callback_(callback) {}

    McpTool(const std::string& name, const std::string& description, const PropertyList& properties,
            ContextToolCallback callback)
        : name_(name),
          description_(description),
          properties_(properties),
          context_callback_(callback) {}

    McpTool(const std::string& name, const std::string& description, const PropertyList& properties,
            AsyncToolCallback callback)
        : name_(name),
          description_(description),
          properties_(properties),
          async_callback_(std::move(callback)) {}

    void set_user_only(bool user_only) { user_only_ = user_only; }
    inline const std::string& name() const { return name_; }
    inline const std::string& description() const { return description_; }
    inline const PropertyList& properties() const { return properties_; }
    inline bool user_only() const { return user_only_; }
    inline bool is_async() const { return static_cast<bool>(async_callback_); }

    std::string to_json() const {
        std::vector<std::string> required = properties_.GetRequired();

        CJsonUniquePtr json(cJSON_CreateObject());
        if (json == nullptr) {
            return {};
        }
        cJSON_AddStringToObject(json.get(), "name", name_.c_str());
        cJSON_AddStringToObject(json.get(), "description", description_.c_str());

        CJsonUniquePtr input_schema(cJSON_CreateObject());
        if (input_schema == nullptr) {
            return {};
        }
        cJSON_AddStringToObject(input_schema.get(), "type", "object");

        CJsonUniquePtr properties = properties_.to_cjson();
        if (properties == nullptr ||
            !cJSON_AddItemToObject(input_schema.get(), "properties", properties.get())) {
            return {};
        }
        properties.release();

        if (!required.empty()) {
            CJsonUniquePtr required_array(cJSON_CreateArray());
            if (required_array == nullptr) {
                return {};
            }
            for (const auto& property : required) {
                CJsonUniquePtr item(cJSON_CreateString(property.c_str()));
                if (item == nullptr || !cJSON_AddItemToArray(required_array.get(), item.get())) {
                    return {};
                }
                item.release();
            }
            if (!cJSON_AddItemToObject(input_schema.get(), "required", required_array.get())) {
                return {};
            }
            required_array.release();
        }

        if (!cJSON_AddItemToObject(json.get(), "inputSchema", input_schema.get())) {
            return {};
        }
        input_schema.release();

        // Add audience annotation if the tool is user only (invisible to AI)
        if (user_only_) {
            CJsonUniquePtr annotations(cJSON_CreateObject());
            CJsonUniquePtr audience(cJSON_CreateArray());
            CJsonUniquePtr user(cJSON_CreateString("user"));
            if (annotations == nullptr || audience == nullptr || user == nullptr ||
                !cJSON_AddItemToArray(audience.get(), user.get())) {
                return {};
            }
            user.release();
            if (!cJSON_AddItemToObject(annotations.get(), "audience", audience.get())) {
                return {};
            }
            audience.release();
            if (!cJSON_AddItemToObject(json.get(), "annotations", annotations.get())) {
                return {};
            }
            annotations.release();
        }

        CJsonStringUniquePtr json_str(cJSON_PrintUnformatted(json.get()));
        return json_str != nullptr ? std::string(json_str.get()) : std::string();
    }

    /// @brief 把工具返回值编码成 MCP 结果文本；同步/异步工具共用
    static std::expected<std::string, std::string> EncodeResult(ToolResult callback_result,
                                                                const McpRequestContext& context) {
        if (!callback_result) {
            return std::unexpected(std::move(callback_result.error()));
        }
        ReturnValue return_value = std::move(*callback_result);
        std::unique_ptr<ImageContent> owned_image;
        CJsonUniquePtr owned_json;
        if (std::holds_alternative<ImageContent*>(return_value)) {
            owned_image.reset(std::get<ImageContent*>(return_value));
        } else if (std::holds_alternative<cJSON*>(return_value)) {
            owned_json.reset(std::get<cJSON*>(return_value));
        }

        // 返回结果
        CJsonUniquePtr result(cJSON_CreateObject());
        CJsonUniquePtr content(cJSON_CreateArray());
        if (result == nullptr || content == nullptr) {
            return std::unexpected("Failed to allocate MCP result");
        }

        if (std::holds_alternative<ImageContent*>(return_value)) {
            if (owned_image == nullptr) {
                return std::unexpected("MCP tool returned an empty image");
            }
            CJsonUniquePtr image(context.modern ? owned_image->to_json_value()
                                                : CJsonUniquePtr(cJSON_CreateObject()));
            if (image == nullptr) {
                return std::unexpected("Failed to allocate MCP image result");
            }
            if (!context.modern) {
                cJSON_AddStringToObject(image.get(), "type", "image");
                cJSON_AddStringToObject(image.get(), "image", owned_image->to_json().c_str());
            }
            if (!cJSON_AddItemToArray(content.get(), image.get())) {
                return std::unexpected("Failed to create MCP image result");
            }
            image.release();
        } else {
            CJsonUniquePtr text(cJSON_CreateObject());
            if (text == nullptr) {
                return std::unexpected("Failed to allocate MCP text result");
            }
            cJSON_AddStringToObject(text.get(), "type", "text");
            if (std::holds_alternative<std::string>(return_value)) {
                cJSON_AddStringToObject(text.get(), "text",
                                        std::get<std::string>(return_value).c_str());
            } else if (std::holds_alternative<bool>(return_value)) {
                cJSON_AddStringToObject(text.get(), "text",
                                        std::get<bool>(return_value) ? "true" : "false");
            } else if (std::holds_alternative<int>(return_value)) {
                cJSON_AddStringToObject(text.get(), "text",
                                        std::to_string(std::get<int>(return_value)).c_str());
            } else if (std::holds_alternative<cJSON*>(return_value)) {
                CJsonStringUniquePtr json_str(cJSON_PrintUnformatted(owned_json.get()));
                cJSON_AddStringToObject(text.get(), "text",
                                        json_str != nullptr ? json_str.get() : "{}");
            }
            if (!cJSON_AddItemToArray(content.get(), text.get())) {
                return std::unexpected("Failed to create MCP text result");
            }
            text.release();
        }
        if (!cJSON_AddItemToObject(result.get(), "content", content.get())) {
            return std::unexpected("Failed to create MCP result");
        }
        content.release();
        cJSON_AddBoolToObject(result.get(), "isError", false);

        CJsonStringUniquePtr json_str(cJSON_PrintUnformatted(result.get()));
        if (json_str == nullptr) {
            return std::unexpected("Failed to serialize MCP result");
        }
        return std::string(json_str.get());
    }

    std::expected<std::string, std::string> Call(const PropertyList& properties,
                                                 const McpRequestContext& context = {}) {
        auto callback_result = context_callback_ != nullptr ? context_callback_(properties, context)
                                                            : callback_(properties);
        return EncodeResult(std::move(callback_result), context);
    }

    /// @brief 异步工具入口：立即返回，结果通过 done 回调交回
    void CallAsync(const PropertyList& properties, const McpRequestContext& context, ToolDone done) {
        async_callback_(properties, context, std::move(done));
    }
};

class McpServer {
public:
    using ResponseSender = std::function<void(const std::string&)>;
    static McpServer& GetInstance() {
        static McpServer instance;
        return instance;
    }

    void AddCommonTools();
    void AddUserOnlyTools();
    // Print the inventory once registration is complete. Deliberately states the counts and
    // nothing else: how many a server will accept is the server's policy, not something the
    // firmware should hardcode a number for. The counts are enough - whoever adds a tool can
    // see what the total became.
    void LogToolInventory() const;
    void AddTool(std::unique_ptr<McpTool> tool);
    void RemoveTool(std::string_view name);
    void AddTool(const std::string& name, const std::string& description,
                 const PropertyList& properties, ToolCallback callback);
    void AddTool(const std::string& name, const std::string& description,
                 const PropertyList& properties, ContextToolCallback callback);
    void AddTool(const std::string& name, const std::string& description,
                 const PropertyList& properties, AsyncToolCallback callback);
    void AddUserOnlyTool(const std::string& name, const std::string& description,
                         const PropertyList& properties, ToolCallback callback);
    void AddUserOnlyTool(const std::string& name, const std::string& description,
                         const PropertyList& properties, AsyncToolCallback callback);
    void ParseMessage(const cJSON* json, ResponseSender response_sender = nullptr);
    void ParseMessage(const std::string& message, ResponseSender response_sender = nullptr);

private:
    McpServer();
    ~McpServer();

    void ParseCapabilities(const cJSON* capabilities);

    void SendResponse(const std::string& payload, const ResponseSender& response_sender);
    /// @brief 同步/异步工具共用的结果回复：统一处理 modern 错误包装
    void ReplyToolResult(const McpRequestContext& context,
                         const std::expected<std::string, std::string>& result,
                         const ResponseSender& response_sender);
    void ReplyResult(const McpRequestContext& context, const std::string& result,
                     const ResponseSender& response_sender);
    void ReplyError(const McpRequestContext& context, const std::string& message,
                    const ResponseSender& response_sender);
    void ReplyError(const McpRequestContext& context, int code, const std::string& message,
                    const ResponseSender& response_sender, const std::string& data = {});

    void GetToolsList(const McpRequestContext& context, const std::string& cursor,
                      bool list_user_only_tools, const ResponseSender& response_sender);
    std::shared_ptr<McpTool> FindTool(std::string_view name) const;
    void DoToolCall(McpRequestContext context, std::shared_ptr<McpTool> tool,
                    const cJSON* tool_arguments, ResponseSender response_sender);

    mutable std::mutex tools_mutex_;
    std::vector<std::shared_ptr<McpTool>> tools_;
};

#endif  // MCP_SERVER_H
