#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {

enum class ErrorCode : std::uint32_t {
    kOk = 0,

    kUnknown = 1000,
    kInternal = 1001,
    kInvalidArgument = 1002,
    kNotImplemented = 1003,
    kTimeout = 1004,
    kCancelled = 1005,

    kParseError = 1100,
    kJsonSyntax = 1101,
    kYamlSyntax = 1102,
    kFieldMissing = 1103,
    kTypeMismatch = 1104,

    kSchemaViolation = 1200,
    kUnitMismatch = 1201,
    kCapabilityMissing = 1202,

    kCycleDetected = 1300,
    kPinTypeMismatch = 1301,
    kMissingDependency = 1302,

    kRuntimeError = 1400,
    kTaskFailed = 1401,
    kResourceExhausted = 1402,

    kIoError = 1500,
    kFileNotFound = 1501,
    kPermissionDenied = 1502,

    kPluginError = 1600,
    kPluginNotFound = 1601,
    kPluginVersionMismatch = 1602,

    kCacheError = 1700,
    kCacheCorrupt = 1701,
};

[[nodiscard]] std::string_view to_string(ErrorCode code) noexcept;

[[nodiscard]] constexpr std::uint32_t to_uint32(ErrorCode code) noexcept {
    return static_cast<std::uint32_t>(code);
}

class Status {
public:
    [[nodiscard]] static Status Ok() noexcept;
    [[nodiscard]] static Status Error(ErrorCode code, std::string message) noexcept;
    [[nodiscard]] static Status Error(ErrorCode code,
                                      std::string message,
                                      std::string location) noexcept;

    [[nodiscard]] bool ok() const noexcept { return code_ == ErrorCode::kOk; }
    [[nodiscard]] bool is_error() const noexcept { return !ok(); }
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    [[nodiscard]] const std::string& location() const noexcept { return location_; }

    [[nodiscard]] bool operator==(const Status& rhs) const noexcept {
        return code_ == rhs.code_ && message_ == rhs.message_;
    }

    [[nodiscard]] bool operator!=(const Status& rhs) const noexcept {
        return !(*this == rhs);
    }

private:
    ErrorCode code_ = ErrorCode::kOk;
    std::string message_;
    std::string location_;
};

class Error {
public:
    ErrorCode code = ErrorCode::kUnknown;
    std::string message;
    std::string module;
    std::string node_id;
    std::string pin_id;
    std::string field_path;
    std::string suggestion;

    [[nodiscard]] static Error from_status(Status status) noexcept;
    [[nodiscard]] Status to_status() const noexcept;
};

// =============================================================================
// ErrorCategory — 统一错误分类（用户/模型/系统/取消/内部）
//   用于 Diagnostic、Report、RunSnapshot 聚合展示
// =============================================================================

enum class ErrorCategory : std::uint8_t {
    kNone     = 0,  ///< 成功 / 无错误
    kUser     = 1,  ///< 用户输入错误（参数/配置/类型不匹配）
    kModel    = 2,  ///< 模型/插件执行错误
    kSystem   = 3,  ///< 系统资源错误（IO/内存/超时）
    kCancelled = 4, ///< 操作被取消
    kInternal = 5,  ///< 框架内部错误（不应发生）
};

/// @brief 根据 ErrorCode 推断错误分类。
[[nodiscard]] ErrorCategory categorize(ErrorCode code) noexcept;

}  // namespace openocean
