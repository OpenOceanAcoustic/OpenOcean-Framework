#pragma once
/// @file diagnostic.hpp
/// @brief Diagnostic — 结构化诊断消息。
///
/// 设计参考基础设施设计评审 §22：
///   每条诊断消息携带 code、message、run_id、node_id、pin_id、
///   field_path 和 suggestion 字段，用于精确定位问题和给出修复建议。

#include "severity.hpp"

#include <string>

namespace openocean {
namespace diagnostics {

// =============================================================================
// Diagnostic — 单条诊断消息
// =============================================================================

/// @brief 结构化诊断消息，可序列化为 JSON。
///
/// 用于：
///   - Graph Compiler 的类型错误（带 NodeId/PinId）
///   - Runtime 的执行失败（带 RunId）
///   - Plugin 的版本不兼容警告
///
/// 所有字段均可选（空字符串表示不适用），
/// 但 code 和 message 必须至少一方非空。
struct Diagnostic {
    Severity severity = Severity::kError;  ///< 严重级别
    std::string code;                       ///< 稳定错误码（如 "OO-COMPILER-TYPE-001"）
    std::string message;                    ///< 人类可读的消息
    std::string run_id;                     ///< 运行 ID
    std::string node_id;                    ///< 图内节点 ID
    std::string pin_id;                     ///< Pin ID
    std::string field_path;                 ///< 字段路径（点分隔）
    std::string suggestion;                 ///< 修复建议

    /// @brief 构建一条简单的错误消息。
    [[nodiscard]] static Diagnostic error(std::string code, std::string message) noexcept {
        Diagnostic d;
        d.severity = Severity::kError;
        d.code     = std::move(code);
        d.message  = std::move(message);
        return d;
    }

    /// @brief 构建一条警告消息。
    [[nodiscard]] static Diagnostic warning(std::string code, std::string message) noexcept {
        Diagnostic d;
        d.severity = Severity::kWarning;
        d.code     = std::move(code);
        d.message  = std::move(message);
        return d;
    }

    /// @brief 构建一条信息消息。
    [[nodiscard]] static Diagnostic info(std::string message) noexcept {
        Diagnostic d;
        d.severity = Severity::kInfo;
        d.message  = std::move(message);
        return d;
    }
};

}  // namespace diagnostics
}  // namespace openocean
