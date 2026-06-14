/// @file diagnostic_sink.cpp
/// @brief DiagnosticSink 的实现。

#include "openocean/diagnostics/diagnostic_sink.hpp"

#include <algorithm>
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
    for (const auto& d : diagnostics_) {
        if (static_cast<int>(d.severity) >= static_cast<int>(min_severity)) {
            result.push_back(d);
        }
    }
    return result;
}

std::vector<Diagnostic> DiagnosticSink::collect_for_node(const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Diagnostic> result;
    for (const auto& d : diagnostics_) {
        if (d.node_id == node_id) {
            result.push_back(d);
        }
    }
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
    std::size_t count = 0;
    for (const auto& d : diagnostics_) {
        if (d.severity == Severity::kError || d.severity == Severity::kFatal) {
            ++count;
        }
    }
    return count;
}

std::size_t DiagnosticSink::warning_count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t count = 0;
    for (const auto& d : diagnostics_) {
        if (d.severity == Severity::kWarning) {
            ++count;
        }
    }
    return count;
}

}  // namespace diagnostics
}  // namespace openocean
