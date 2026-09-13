#pragma once
/// @file diagnostic.hpp
/// @brief Diagnostic — 结构化诊断消息。
///
/// 设计参考基础设施设计评审 §22：
///   每条诊断消息携带 code、message、run_id、node_id、pin_id、
///   field_path 和 suggestion 字段，用于精确定位问题和给出修复建议。

#include "severity.hpp"
#include "openocean/base/status.hpp"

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

    std::string asset_id{};                 ///< Locked authoring asset identity
    std::string call_site_path{};           ///< Exact nested invocation path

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

    /// @brief 从 Status 转换（绑定 RunId/NodeId/PinId）。
    /// 用于 Runtime 失败时生成可追溯到 UI 的诊断消息。
    [[nodiscard]] static Diagnostic from_status(const Status& s,
                                                  const std::string& run_id = "",
                                                  const std::string& node_id = "",
                                                  const std::string& pin_id = "") noexcept {
        Diagnostic d;
        d.severity = s.ok() ? Severity::kInfo : Severity::kError;
        d.code     = std::string(to_string(s.code()));
        d.message  = s.message();
        d.run_id   = run_id;
        d.node_id  = node_id.empty() ? s.node_id() : node_id;
        d.pin_id   = pin_id.empty() ? s.pin_id() : pin_id;
        d.field_path = s.field_path();
        d.suggestion = s.suggestion();
        return d;
    }

    /// @brief 统一错误分类（用户/模型/系统/取消/内部）。
    [[nodiscard]] ErrorCategory category() const noexcept;
};

}  // namespace diagnostics
}  // namespace openocean
