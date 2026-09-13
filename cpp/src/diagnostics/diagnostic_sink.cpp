/// @file diagnostic_sink.cpp
/// @brief DiagnosticSink 的实现。

#include "openocean/diagnostics/diagnostic_sink.hpp"

#include <algorithm>
#include <iterator>
#include <mutex>

namespace openocean {
namespace diagnostics {

// =============================================================================
// 写入
// =============================================================================

void DiagnosticSink::emit(Diagnostic diag) {
    std::lock_guard<std::mutex> lock(mutex_);
    diagnostics_.emplace_back(std::move(diag));
}

// =============================================================================
// 收集
// =============================================================================

std::vector<Diagnostic> DiagnosticSink::collect_all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return diagnostics_;
}

std::vector<Diagnostic> DiagnosticSink::collect_filtered(Severity min_severity) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Diagnostic> result;
    result.reserve(diagnostics_.size());
    std::copy_if(
        diagnostics_.begin(), diagnostics_.end(), std::back_inserter(result),
        [min_severity](const auto& diagnostic) { return diagnostic.severity >= min_severity; });
    return result;
}

std::vector<Diagnostic> DiagnosticSink::collect_for_node(const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Diagnostic> result;
    std::copy_if(diagnostics_.begin(), diagnostics_.end(), std::back_inserter(result),
                 [&node_id](const auto& diagnostic) { return diagnostic.node_id == node_id; });
    return result;
}

// =============================================================================
// 统计
// =============================================================================

std::size_t DiagnosticSink::count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return diagnostics_.size();
}

void DiagnosticSink::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    diagnostics_.clear();
}

std::size_t DiagnosticSink::error_count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<std::size_t>(
        std::count_if(diagnostics_.begin(), diagnostics_.end(), [](const auto& d) {
            return d.severity == Severity::kError || d.severity == Severity::kFatal;
        }));
}

std::size_t DiagnosticSink::warning_count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<std::size_t>(
        std::count_if(diagnostics_.begin(), diagnostics_.end(),
                      [](const auto& d) { return d.severity == Severity::kWarning; }));
}

}  // namespace diagnostics
}  // namespace openocean
