#include "openocean/provenance/run_snapshot_comparator.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "openocean/identity/semantic_value.hpp"

namespace openocean {
namespace provenance {

namespace {

template <typename T>
void add_difference(std::vector<std::string>& differences, const std::string& field,
                    const T& expected, const T& actual) {
    if (expected == actual) return;
    differences.push_back(field);
}

[[nodiscard]] diagnostics::Diagnostic consistency_error(std::string code, std::string message,
                                                        std::string node_id = {},
                                                        std::string field_path = {},
                                                        std::string suggestion = {}) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.node_id = std::move(node_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    return diagnostic;
}

[[nodiscard]] std::string node_key(const NodeExecutionRecord& node) {
    if (!node.node_id.empty()) return node.node_id;
    return "task-" + std::to_string(node.task_id);
}

[[nodiscard]] std::vector<NodeExecutionRecord> sorted_nodes(
    std::vector<NodeExecutionRecord> nodes) {
    std::sort(nodes.begin(), nodes.end(), [](const auto& lhs, const auto& rhs) {
        return std::make_tuple(node_key(lhs), lhs.task_id) <
               std::make_tuple(node_key(rhs), rhs.task_id);
    });
    return nodes;
}

[[nodiscard]] std::vector<DiagnosticRecord> sorted_diagnostics(
    std::vector<DiagnosticRecord> diagnostics) {
    std::sort(diagnostics.begin(), diagnostics.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.code, lhs.node_id, lhs.pin_id, lhs.field_path, lhs.message) <
               std::tie(rhs.code, rhs.node_id, rhs.pin_id, rhs.field_path, rhs.message);
    });
    return diagnostics;
}

[[nodiscard]] std::vector<CacheRecord> sorted_cache_records(std::vector<CacheRecord> records) {
    std::sort(records.begin(), records.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.node_id, lhs.cache_key, lhs.outcome, lhs.message) <
               std::tie(rhs.node_id, rhs.cache_key, rhs.outcome, rhs.message);
    });
    return records;
}

[[nodiscard]] std::vector<InputDigest> sorted_inputs(std::vector<InputDigest> inputs) {
    std::sort(inputs.begin(), inputs.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.node_id, lhs.pin_id, lhs.id) <
               std::tie(rhs.node_id, rhs.pin_id, rhs.id);
    });
    return inputs;
}

[[nodiscard]] std::vector<OutputDigest> sorted_outputs(std::vector<OutputDigest> outputs) {
    std::sort(outputs.begin(), outputs.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.node_id, lhs.pin_id, lhs.id) <
               std::tie(rhs.node_id, rhs.pin_id, rhs.id);
    });
    return outputs;
}

void scrub_timestamps(RunSnapshot& snapshot) {
    snapshot.metadata.started_unix_millis = 0;
    snapshot.metadata.finished_unix_millis = 0;
    for (auto& node : snapshot.nodes) {
        node.started_unix_millis = 0;
        node.finished_unix_millis = 0;
    }
    for (auto& cache : snapshot.cache_records) {
        cache.timestamp_unix_millis = 0;
    }
}

[[nodiscard]] std::map<std::string, const NodeExecutionRecord*> node_record_index(
    const RunSnapshot& snapshot) {
    std::map<std::string, const NodeExecutionRecord*> index;
    for (const auto& node : snapshot.nodes) {
        index.emplace(node_key(node), &node);
    }
    return index;
}

[[nodiscard]] bool has_status_fact(const NodeExecutionRecord& node) noexcept {
    return node.completed || node.failed || node.cancelled || node.skipped_by_cache ||
           node.skipped_by_resume || node.skipped_by_control ||
           node.attributes.find("lifecycle.state") != node.attributes.end();
}

}  // namespace

RunSnapshotComparison compare_run_snapshots(const RunSnapshot& expected, const RunSnapshot& actual,
                                            const RunSnapshotCompareOptions& options) {
    RunSnapshot lhs = expected;
    RunSnapshot rhs = actual;
    if (options.ignore_timestamps) {
        scrub_timestamps(lhs);
        scrub_timestamps(rhs);
    }
    lhs.nodes = sorted_nodes(std::move(lhs.nodes));
    rhs.nodes = sorted_nodes(std::move(rhs.nodes));
    lhs.diagnostics = sorted_diagnostics(std::move(lhs.diagnostics));
    rhs.diagnostics = sorted_diagnostics(std::move(rhs.diagnostics));
    lhs.cache_records = sorted_cache_records(std::move(lhs.cache_records));
    rhs.cache_records = sorted_cache_records(std::move(rhs.cache_records));
    lhs.inputs = sorted_inputs(std::move(lhs.inputs));
    rhs.inputs = sorted_inputs(std::move(rhs.inputs));
    lhs.outputs = sorted_outputs(std::move(lhs.outputs));
    rhs.outputs = sorted_outputs(std::move(rhs.outputs));

    RunSnapshotComparison comparison;
    add_difference(comparison.differences, "metadata", lhs.metadata, rhs.metadata);
    add_difference(comparison.differences, "environment", lhs.environment, rhs.environment);
    add_difference(comparison.differences, "nodes", lhs.nodes, rhs.nodes);
    add_difference(comparison.differences, "diagnostics", lhs.diagnostics, rhs.diagnostics);
    add_difference(comparison.differences, "cache_records", lhs.cache_records, rhs.cache_records);
    add_difference(comparison.differences, "inputs", lhs.inputs, rhs.inputs);
    add_difference(comparison.differences, "outputs", lhs.outputs, rhs.outputs);
    add_difference(comparison.differences, "simulation", lhs.simulation, rhs.simulation);
    add_difference(comparison.differences, "attributes", lhs.attributes, rhs.attributes);
    return comparison;
}

bool matches_nested_snapshot_source(const compiler::ExecutionPlan& plan,
                                    const NodeExecutionRecord& record) {
    const auto attr = [&](const char* key) -> std::string {
        const auto value = record.attributes.find(key);
        return value == record.attributes.end() ? std::string{} : value->second;
    };
    const auto asset_id = attr("language.asset_id");
    const auto asset_digest = attr("language.asset_digest");
    const auto source_node_id = attr("language.source_node_id");
    const auto frame_id = attr("language.frame_id");
    const auto node_identity = identity::fingerprint_value(
        "openocean.frame_node.v2", nlohmann::json::array({frame_id, source_node_id}));
    if (frame_id.empty() || source_node_id.empty() || attr("language.call_site_path").empty() ||
        !node_identity.ok() || record.node_id != "node." + node_identity.value().to_hex())
        return false;
    return std::any_of(
        plan.language.callables.begin(), plan.language.callables.end(), [&](const auto& callable) {
            return callable.asset_id == asset_id && callable.asset_digest == asset_digest &&
                   std::any_of(
                       callable.nodes.begin(), callable.nodes.end(), [&](const auto& source) {
                           return source.node_id == source_node_id &&
                                  record.manifest_node_id == source.manifest_node_id &&
                                  record.plugin_id == source.plugin_id &&
                                  attr("version_lock.plugin_version") == source.plugin_version;
                       });
        });
}

std::vector<diagnostics::Diagnostic> validate_run_snapshot_consistency(
    const compiler::ExecutionPlan& plan, const runtime::ExecutionResult& execution,
    const RunSnapshot& snapshot) {
    std::vector<diagnostics::Diagnostic> diagnostics;
    auto emit = [&](std::string code, std::string message, std::string node_id,
                    std::string field_path, std::string suggestion) {
        auto diagnostic = consistency_error(std::move(code), std::move(message), std::move(node_id),
                                            std::move(field_path), std::move(suggestion));
        diagnostic.run_id = snapshot.metadata.run_id;
        diagnostics.push_back(std::move(diagnostic));
    };

    if (snapshot.metadata.graph_id != plan.graph_id) {
        emit("OO-SNAPSHOT-CONSISTENCY-001", "RunSnapshot graph_id does not match ExecutionPlan", {},
             "metadata.graph_id", "Write snapshots from the same plan executed by Runner.");
    }
    if (snapshot.metadata.plan_id != plan.id) {
        emit("OO-SNAPSHOT-CONSISTENCY-002", "RunSnapshot plan_id does not match ExecutionPlan", {},
             "metadata.plan_id", "Write snapshots from the same plan executed by Runner.");
    }

    const auto nodes = node_record_index(snapshot);
    if (nodes.size() != snapshot.nodes.size()) {
        emit("OO-SNAPSHOT-CONSISTENCY-003", "RunSnapshot contains duplicate node records", {},
             "nodes", "Record each plan node exactly once.");
    }
    std::size_t root_record_count = 0;
    for (const auto& record : snapshot.nodes) {
        const bool root = std::any_of(plan.nodes.begin(), plan.nodes.end(), [&](const auto& node) {
            return node.node_id == record.node_id;
        });
        if (root)
            ++root_record_count;
        else if (!matches_nested_snapshot_source(plan, record)) {
            emit("OO-SNAPSHOT-CONSISTENCY-007",
                 "Nested record does not match a locked callable source", record.node_id,
                 "nodes.attributes.language",
                 "Preserve exact asset, frame and source node identities.");
        }
    }
    if (root_record_count != plan.nodes.size()) {
        emit("OO-SNAPSHOT-CONSISTENCY-004",
             "RunSnapshot node count does not match ExecutionPlan node count", {}, "nodes",
             "Ensure every plan node receives an auditable snapshot record.");
    }

    for (const auto& node : plan.nodes) {
        const auto found = nodes.find(node.node_id);
        if (found == nodes.end()) {
            emit("OO-SNAPSHOT-CONSISTENCY-005", "RunSnapshot is missing a plan node record",
                 node.node_id, "nodes",
                 "Add a completed, failed, skipped, cancelled, or pending node record.");
            continue;
        }
        const auto* record = found->second;
        if (!has_status_fact(*record)) {
            emit("OO-SNAPSHOT-CONSISTENCY-006",
                 "RunSnapshot node record has no lifecycle status fact", node.node_id,
                 "nodes." + node.node_id,
                 "Record completed, failed, skipped, cancelled, or lifecycle.state.");
        }
    }

    std::size_t succeeded = 0;
    std::size_t failed = 0;
    std::size_t handled_failures = 0;
    std::size_t cancelled = 0;
    std::size_t skipped_by_cache = 0;
    std::size_t skipped_by_resume = 0;
    std::size_t skipped_by_control = 0;
    for (const auto& node : snapshot.nodes) {
        if (std::none_of(plan.nodes.begin(), plan.nodes.end(),
                         [&](const auto& root) { return root.node_id == node.node_id; }))
            continue;
        if (node.failed && node.failure_handled) {
            ++handled_failures;
        } else if (node.failed) {
            ++failed;
        }
        if (node.cancelled) ++cancelled;
        if (node.skipped_by_cache) ++skipped_by_cache;
        if (node.skipped_by_resume) ++skipped_by_resume;
        if (node.skipped_by_control) ++skipped_by_control;
        if (node.completed && !node.skipped_by_cache && !node.skipped_by_resume &&
            !node.skipped_by_control) {
            ++succeeded;
        }
    }

    if (execution.succeeded != succeeded) {
        emit("OO-SNAPSHOT-CONSISTENCY-010",
             "RunSnapshot succeeded node count does not match ExecutionResult", {},
             "nodes.completed", "Keep Runtime node events and ExecutionResult counters aligned.");
    }
    if (execution.failed != failed) {
        emit("OO-SNAPSHOT-CONSISTENCY-011",
             "RunSnapshot failed node count does not match ExecutionResult", {}, "nodes.failed",
             "Keep Runtime failure events and ExecutionResult counters aligned.");
    }
    if (execution.cancelled != cancelled) {
        emit("OO-SNAPSHOT-CONSISTENCY-012",
             "RunSnapshot cancelled node count does not match ExecutionResult", {},
             "nodes.cancelled",
             "Keep Runtime cancellation events and ExecutionResult counters aligned.");
    }
    if (execution.skipped_by_cache != skipped_by_cache) {
        emit("OO-SNAPSHOT-CONSISTENCY-013",
             "RunSnapshot cache-skip node count does not match ExecutionResult", {},
             "nodes.skipped_by_cache", "Record every cache skip with a node and cache record.");
    }
    if (execution.skipped_by_resume != skipped_by_resume) {
        emit("OO-SNAPSHOT-CONSISTENCY-014",
             "RunSnapshot resume-skip node count does not match ExecutionResult", {},
             "nodes.skipped_by_resume", "Record every resume skip with a node record.");
    }
    if (execution.handled_failures != handled_failures) {
        emit("OO-SNAPSHOT-CONSISTENCY-016",
             "RunSnapshot handled-failure count does not match ExecutionResult", {},
             "nodes.failure_handled",
             "Keep explicit recovery routing and Snapshot failure facts aligned.");
    }
    if (execution.skipped_by_control != skipped_by_control) {
        emit("OO-SNAPSHOT-CONSISTENCY-015",
             "RunSnapshot control-skip node count does not match ExecutionResult", {},
             "nodes.skipped_by_control",
             "Record every unselected hybrid branch as skipped_by_control.");
    }

    if (execution.all_succeeded && snapshot.metadata.outcome != RunOutcome::kSucceeded) {
        emit("OO-SNAPSHOT-CONSISTENCY-020",
             "Successful ExecutionResult must produce a succeeded RunSnapshot", {},
             "metadata.outcome", "Use RunSnapshotBuilder::finish with the Runtime outcome.");
    }
    if (execution.completed_with_recovery &&
        snapshot.metadata.outcome != RunOutcome::kCompletedWithRecovery) {
        emit("OO-SNAPSHOT-CONSISTENCY-024",
             "Recovered ExecutionResult must produce a completed_with_recovery RunSnapshot", {},
             "metadata.outcome", "Preserve handled failures instead of rewriting them as success.");
    }
    if (execution.failed > 0 && snapshot.metadata.outcome != RunOutcome::kFailed) {
        emit("OO-SNAPSHOT-CONSISTENCY-021",
             "Failed ExecutionResult must produce a failed RunSnapshot", {}, "metadata.outcome",
             "Use RunSnapshotBuilder::finish with the Runtime outcome.");
    }
    if (execution.cancelled > 0 && execution.failed == 0 &&
        snapshot.metadata.outcome != RunOutcome::kCancelled) {
        emit("OO-SNAPSHOT-CONSISTENCY-022",
             "Cancelled ExecutionResult must produce a cancelled RunSnapshot", {},
             "metadata.outcome", "Use RunSnapshotBuilder::finish with the Runtime outcome.");
    }
    if (execution.paused > 0 && execution.failed == 0 && execution.cancelled == 0 &&
        snapshot.metadata.outcome != RunOutcome::kPaused) {
        emit("OO-SNAPSHOT-CONSISTENCY-023",
             "Paused ExecutionResult must produce a paused RunSnapshot", {}, "metadata.outcome",
             "Use RunSnapshotBuilder::finish with the Runtime outcome.");
    }

    return diagnostics;
}

}  // namespace provenance
}  // namespace openocean
