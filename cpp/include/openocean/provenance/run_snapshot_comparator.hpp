#pragma once
/// @file run_snapshot_comparator.hpp
/// @brief Stable RunSnapshot comparison and consistency checks for Core gates.

#include <string>
#include <vector>

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/runtime/execution_result.hpp"
#include "run_snapshot.hpp"

namespace openocean {
namespace provenance {

struct RunSnapshotCompareOptions {
    bool ignore_timestamps = true;
};

struct RunSnapshotComparison {
    std::vector<std::string> differences;

    [[nodiscard]] bool equal() const noexcept { return differences.empty(); }
};

[[nodiscard]] RunSnapshotComparison compare_run_snapshots(
    const RunSnapshot& expected, const RunSnapshot& actual,
    const RunSnapshotCompareOptions& options = {});

[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_run_snapshot_consistency(
    const compiler::ExecutionPlan& plan, const runtime::ExecutionResult& execution,
    const RunSnapshot& snapshot);

/// Match an instance record to an immutable callable/source definition. This
/// validates observation identity only; it does not authorize skipping execution.
[[nodiscard]] bool matches_nested_snapshot_source(const compiler::ExecutionPlan& plan,
                                                  const NodeExecutionRecord& record);

}  // namespace provenance
}  // namespace openocean
