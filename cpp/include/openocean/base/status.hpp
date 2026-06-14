#pragma once
/// @file status.hpp
/// @brief 核心错误模型：ErrorCode、Status、Error。
///
/// 设计原则：
///   - 错误码（ErrorCode）是稳定的枚举，可序列化、可跨版本比较。
///   - Status 是不可变值类型，表达操作成功或失败，携带错误码和消息。
///   - Error 是更丰富的错误对象，可携带 NodeId、PinId、field_path 和建议修复动作。
///
/// 错误码命名规范：
///   k<Category><Name>  例：kParseError、kSchemaViolation、kCycleDetected
///
/// 错误码编码范围：
///   1000-1099  框架通用
///   1100-1199  解析相关
///   1200-1299  Schema/类型校验
///   1300-1399  图/编译器
///   1400-1499  运行时
///   1500-1599  IO
///   1600-1699  插件
///   1700-1799  缓存
///
/// 工业级命名规范参考：Google Abseil Status / Rust std::result

#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {

// =============================================================================
// ErrorCode — 稳定、可枚举的错误标识符
// =============================================================================

/// @brief 错误码枚举。
///
/// 每个错误码对应一个稳定的整数值，用于跨版本、跨语言的错误传递。
/// 整数值一旦分配即不可变更（向后兼容），新增错误码只能追加。
enum class ErrorCode : std::uint32_t {
    // --- 通用 / 哨兵值 ---
    kOk = 0,           ///< 成功（非错误）

    // --- 框架基础 (1000-1099) ---
    kUnknown        = 1000,  ///< 未知错误
    kInternal       = 1001,  ///< 内部逻辑错误（本不该发生）
    kInvalidArgument = 1002, ///< 调用方传入了非法参数
    kNotImplemented  = 1003, ///< 功能尚未实现
    kTimeout         = 1004, ///< 操作超时
    kCancelled       = 1005, ///< 操作被取消

    // --- 解析 (1100-1199) ---
    kParseError      = 1100,  ///< 通用解析错误
    kJsonSyntax       = 1101, ///< JSON 语法错误
    kYamlSyntax       = 1102, ///< YAML 语法错误
    kFieldMissing     = 1103, ///< 必填字段缺失
    kTypeMismatch     = 1104, ///< 字段类型与 Schema 不匹配

    // --- Schema / 类型校验 (1200-1299) ---
    kSchemaViolation  = 1200,  ///< Schema 校验失败
    kUnitMismatch     = 1201,  ///< 单位不匹配
    kCapabilityMissing = 1202, ///< 所需能力未声明

    // --- 图 / 编译器 (1300-1399) ---
    kCycleDetected     = 1300, ///< 检测到循环依赖
    kPinTypeMismatch   = 1301, ///< Pin 类型不匹配
    kMissingDependency = 1302, ///< 缺少上游依赖

    // --- 运行时 (1400-1499) ---
    kRuntimeError      = 1400, ///< 通用运行时错误
    kTaskFailed        = 1401, ///< 任务执行失败
    kResourceExhausted = 1402, ///< 资源耗尽（内存/文件句柄等）

    // --- IO (1500-1599) ---
    kIoError           = 1500, ///< 通用 IO 错误
    kFileNotFound      = 1501, ///< 文件未找到
    kPermissionDenied  = 1502, ///< 权限不足

    // --- 插件 (1600-1699) ---
    kPluginError       = 1600, ///< 通用插件错误
    kPluginNotFound    = 1601, ///< 插件未找到
    kPluginVersionMismatch = 1602, ///< 插件版本不兼容

    // --- 缓存 (1700-1799) ---
    kCacheError        = 1700, ///< 通用缓存错误
    kCacheCorrupt      = 1701, ///< 缓存数据损坏
};

/// @brief 返回错误码的英文标签（稳定，可用于日志和序列化）。
/// @param code 错误码枚举值。
/// @return 以空字符结尾的字符串视图，生命周期与程序一致。
[[nodiscard]] std::string_view to_string(ErrorCode code) noexcept;

/// @brief 将错误码转换为底层整数（用于序列化）。
[[nodiscard]] constexpr std::uint32_t to_uint32(ErrorCode code) noexcept {
    return static_cast<std::uint32_t>(code);
}

// =============================================================================
// Status — 不可变的操作结果（无返回值时使用）
// =============================================================================

/// @brief 表达某个操作的"成功"或"失败"。
///
/// 当操作不需要返回值（或返回值通过其他方式传递）时使用 Status。
/// 当操作需要返回值时使用 Result<T>（见 result.hpp）。
///
/// Status 是值类型，拷贝成本低（字符串的 COW 由 std::string 处理）。
///
/// 使用示例：
/// @code
///   Status do_something() {
///     if (fail) return Status::Error(ErrorCode::kInvalidArgument, "x must be > 0");
///     return Status::Ok();
///   }
/// @endcode
class Status {
public:
    // --- 工厂方法（静态） ---

    /// @brief 创建表示"成功"的 Status。
    /// @return ok() 为 true 的 Status 对象。
    [[nodiscard]] static Status Ok() noexcept;

    /// @brief 创建表示"失败"的 Status。
    /// @param code 错误码。
    /// @param message 人类可读的错误描述。
    [[nodiscard]] static Status Error(ErrorCode code, std::string message) noexcept;

    /// @brief 创建表示"失败"的 Status，附带源码位置提示。
    /// @param code 错误码。
    /// @param message 人类可读的错误描述。
    /// @param location 源码位置（如 "compiler.cpp:42"）。
    [[nodiscard]] static Status Error(ErrorCode code,
                                      std::string message,
                                      std::string location) noexcept;

    // --- 查询方法 ---

    /// @brief 是否表示成功。
    [[nodiscard]] bool ok() const noexcept { return code_ == ErrorCode::kOk; }

    /// @brief 是否表示失败。
    [[nodiscard]] bool is_error() const noexcept { return !ok(); }

    /// @brief 获取错误码。成功时返回 ErrorCode::kOk。
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }

    /// @brief 获取错误消息。成功时返回空字符串。
    [[nodiscard]] const std::string& message() const noexcept { return message_; }

    /// @brief 获取源码位置提示（可能为空字符串）。
    [[nodiscard]] const std::string& location() const noexcept { return location_; }

    // --- 比较 ---

    /// @brief 基于错误码和消息的相等比较。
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

// =============================================================================
// Error — 携带上下文的丰富错误对象
// =============================================================================

/// @brief 比 Status 更详细的错误描述，用于跨模块错误传递。
///
/// Error 可以携带：
///   - 错误码和消息（继承自 Status 的语义）。
///   - 模块名（如 "compiler"、"runtime"）。
///   - 图内定位信息（NodeId、PinId）。
///   - 字段路径（如 "environment.sound_speed_profile"），供 UI/表单定位。
///   - 修复建议（给低代码用户的下一步操作提示）。
///
/// 诊断 JSON 格式（见基础设施设计评审 §22）：
/// @code
/// {
///   "severity": "error",
///   "code": "OO-COMPILER-TYPE-001",
///   "message": "Pin type mismatch",
///   "run_id": "run-001",
///   "node_id": "node-bellhop",
///   "pin_id": "input-ssp",
///   "field_path": "environment.sound_speed_profile",
///   "suggestion": "Insert PressureFieldToTransferFunction node"
/// }
/// @endcode
class Error {
public:
    ErrorCode code = ErrorCode::kUnknown;  ///< 错误码
    std::string message;                    ///< 人类可读的错误描述
    std::string module;                     ///< 抛出错误的模块名（如 "compiler"）
    std::string node_id;                    ///< 图内节点标识
    std::string pin_id;                     ///< Pin 标识
    std::string field_path;                 ///< 字段路径（点分隔，如 "environment.sound_speed_profile"）
    std::string suggestion;                 ///< 修复建议（面向低代码用户）

    /// @brief 从 Status 创建 Error，保留错误码和消息。
    [[nodiscard]] static Error from_status(Status status) noexcept;

    /// @brief 将 Error 降级为 Status（丢弃 NodeId/PinId 等上下文）。
    [[nodiscard]] Status to_status() const noexcept;
};

}  // namespace openocean
