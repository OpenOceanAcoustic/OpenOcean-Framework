#pragma once
/// @file diagnostic_sink.hpp
/// @brief DiagnosticSink — 线程安全的诊断消息收集器。
///
/// 设计原则（来自基础设施设计评审 §10）：
///   - 支持多线程并发写入。
///   - 支持按 Severity、NodeId、RunId 过滤。
///   - 最终输出为 JSON 数组格式（通过 nlohmann/json）。

#include <mutex>
#include <vector>

#include "diagnostic.hpp"

namespace openocean {
namespace diagnostics {

// =============================================================================
// DiagnosticSink — 诊断收集器
// =============================================================================

/// @brief 线程安全的诊断消息收集器。
///
/// 使用方式：
///   1. 各模块通过 emit() 写入诊断消息。
///   2. 运行结束后通过 collect_all() 获取全部消息。
///   3. 或通过 collect_filtered() 按条件过滤。
///
/// 线程安全：所有公共方法均受互斥锁保护。
///
/// 使用示例：
/// @code
///   DiagnosticSink sink;
///   sink.emit(Diagnostic::error("OO-TYPE-001", "type mismatch"));
///   auto errors = sink.collect_filtered(Severity::kError);
/// @endcode
class DiagnosticSink {
public:
    DiagnosticSink() = default;

    /// @brief 写入一条诊断消息（移动语义优先）。
    void emit(Diagnostic diag);

    /// @brief 获取当前所有消息的副本。
    [[nodiscard]] std::vector<Diagnostic> collect_all() const;

    /// @brief 获取所有满足严重级别的消息。
    /// @param min_severity 最低严重级别（含）。
    [[nodiscard]] std::vector<Diagnostic> collect_filtered(Severity min_severity) const;

    /// @brief 获取与指定 NodeId 相关的所有消息。
    [[nodiscard]] std::vector<Diagnostic> collect_for_node(const std::string& node_id) const;

    /// @brief 当前消息总数。
    [[nodiscard]] std::size_t count() const noexcept;

    /// @brief 清空所有消息。
    void clear();

    /// @brief 错误消息数量。
    [[nodiscard]] std::size_t error_count() const noexcept;

    /// @brief 警告消息数量。
    [[nodiscard]] std::size_t warning_count() const noexcept;

private:
    mutable std::mutex mutex_;
    std::vector<Diagnostic> diagnostics_;
};

}  // namespace diagnostics
}  // namespace openocean
