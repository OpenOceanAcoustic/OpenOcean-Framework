#pragma once
/// @file severity.hpp
/// @brief 诊断严重级别枚举。

#include <string_view>

namespace openocean {
namespace diagnostics {

// =============================================================================
// Severity — 诊断严重级别
// =============================================================================

/// @brief 诊断消息的严重级别。
///
/// 用于过滤和路由：UI 可只显示 error 和 warning，
/// 日志文件可记录全部级别。
enum class Severity : int {
    kDebug = 0,    ///< 调试信息（仅开发环境可见）
    kInfo = 1,     ///< 一般信息（如 "节点执行完成"）
    kWarning = 2,  ///< 警告（如 "使用默认值"）
    kError = 3,    ///< 错误（如 "校验失败"）
    kFatal = 4,    ///< 致命错误（导致运行终止）
};

/// @brief 返回严重级别的英文标签。
[[nodiscard]] constexpr std::string_view to_string(Severity severity) noexcept {
    switch (severity) {
        case Severity::kDebug:
            return "debug";
        case Severity::kInfo:
            return "info";
        case Severity::kWarning:
            return "warning";
        case Severity::kError:
            return "error";
        case Severity::kFatal:
            return "fatal";
    }
    return "unknown";
}

}  // namespace diagnostics
}  // namespace openocean
