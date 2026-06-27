#pragma once
/// @file status.hpp
/// @brief Status 和 Error — 基础设施层错误模型。
///
/// P0 修复（第三轮审计）：
///   Error/Status/Diagnostic 完整上下文往返：
///   - Status 携带 module/node_id/pin_id/field_path/suggestion。
///   - Error::from_status → Status::to_error → Status 往返零信息丢失。
///   - M05 Schema/Graph/M06 Runtime 的诊断可追溯到具体 Pin/字段。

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
    kPaused = 1006,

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

// =============================================================================
// Status — 轻量级操作结果（可携带完整 Error 上下文）
// =============================================================================

/// @brief 操作结果：Ok 或 Error(code, message, context)。
///
/// P0 修复：Status 现在携带 module/node_id/pin_id/field_path/suggestion，
/// 确保 Error↔Status 往返零信息丢失。
class Status {
public:
    // ---- 工厂 ----

    [[nodiscard]] static Status Ok() noexcept;

    /// @brief 简单错误（仅有 code + message）。
    [[nodiscard]] static Status Error(ErrorCode code, std::string message) noexcept;

    /// @brief 带位置的错误。
    [[nodiscard]] static Status Error(ErrorCode code, std::string message,
                                      std::string location) noexcept;

    /// @brief 完整上下文错误（module/node/pin/field/suggestion）。
    [[nodiscard]] static Status Error(ErrorCode code, std::string message,
                                      std::string location,
                                      std::string node_id,
                                      std::string pin_id,
                                      std::string field_path,
                                      std::string suggestion) noexcept;

    // ---- 查询 ----

    [[nodiscard]] bool ok() const noexcept { return code_ == ErrorCode::kOk; }
    [[nodiscard]] bool is_error() const noexcept { return !ok(); }
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    [[nodiscard]] const std::string& location() const noexcept { return location_; }
    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] const std::string& pin_id() const noexcept { return pin_id_; }
    [[nodiscard]] const std::string& field_path() const noexcept { return field_path_; }
    [[nodiscard]] const std::string& suggestion() const noexcept { return suggestion_; }

    // ---- 比较 ----

    [[nodiscard]] bool operator==(const Status& rhs) const noexcept {
        return code_ == rhs.code_ && message_ == rhs.message_;
    }
    [[nodiscard]] bool operator!=(const Status& rhs) const noexcept {
        return !(*this == rhs);
    }

private:
    ErrorCode code_ = ErrorCode::kOk;
    std::string message_;
    std::string location_;      ///< 模块/文件名（如 "base/status.cpp" 或 "schema"）
    std::string node_id_;       ///< 图内节点 ID
    std::string pin_id_;        ///< Pin ID
    std::string field_path_;    ///< 字段路径（点分隔）
    std::string suggestion_;    ///< 修复建议
};

// =============================================================================
// Error — 可完整序列化的错误上下文
// =============================================================================

/// @brief 可序列化的完整错误信息（用于 Diagnostic/Report/RunSnapshot）。
///
/// Error 与 Status 双向转换保证零信息丢失。
class Error {
public:
    ErrorCode code = ErrorCode::kUnknown;
    std::string message;
    std::string module;         ///< 模块名（如 "schema"/"runtime"/"cache"）
    std::string node_id;        ///< 图内节点 ID
    std::string pin_id;         ///< Pin ID
    std::string field_path;     ///< 字段路径（点分隔）
    std::string suggestion;     ///< 修复建议

    /// @brief 从 Status 构建 Error（保留全部上下文字段）。
    [[nodiscard]] static Error from_status(const Status& status) noexcept;

    /// @brief 转换为 Status（保留全部上下文字段）。
    [[nodiscard]] Status to_status() const noexcept;
};

// =============================================================================
// ErrorCategory
// =============================================================================

enum class ErrorCategory : std::uint8_t {
    kNone      = 0,
    kUser      = 1,
    kModel     = 2,
    kSystem    = 3,
    kCancelled = 4,
    kInternal  = 5,
};

[[nodiscard]] ErrorCategory categorize(ErrorCode code) noexcept;

}  // namespace openocean
