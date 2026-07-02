#include "openocean/provenance/run_snapshot_comparator.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;
using namespace openocean::provenance;

namespace {

RunSnapshot snapshot_fixture() {
    RunSnapshot snapshot;
    snapshot.metadata.run_id = "run-core";
    snapshot.metadata.graph_id = "graph-core";
    snapshot.metadata.plan_id = "plan-core";
    snapshot.metadata.workflow_name = "core-workflow";
    snapshot.metadata.started_unix_millis = 100;
    snapshot.metadata.finished_unix_millis = 200;
    snapshot.metadata.outcome = RunOutcome::kSucceeded;
    snapshot.attributes["plan_digest"] = "abc";

    NodeExecutionRecord source;
    source.task_id = 1;
    source.node_id = "source";
    source.manifest_node_id = "Source";
    source.plugin_id = "openocean.core";
    source.completed = true;
    source.started_unix_millis = 110;
    source.finished_unix_millis = 150;
    source.attributes["lifecycle.state"] = "succeeded";

    NodeExecutionRecord sink;
    sink.task_id = 2;
    sink.node_id = "sink";
    sink.manifest_node_id = "Sink";
    sink.plugin_id = "openocean.core";
    sink.completed = true;
    sink.skipped_by_cache = true;
    sink.cache_key = "cache:sink";
    sink.started_unix_millis = 0;
    sink.finished_unix_millis = 180;
    sink.attributes["lifecycle.state"] = "skipped_by_cache";

    snapshot.nodes = {std::move(sink), std::move(source)};
    snapshot.cache_records.push_back(CacheRecord{
        .node_id = "sink",
        .cache_key = "cache:sink",
        .outcome = "hit",
        .message = "cache:sink",
        .timestamp_unix_millis = 180,
    });
    return snapshot;
}

compiler::ExecutionPlan plan_fixture() {
    compiler::ExecutionPlan plan;
    plan.id = "plan-core";
    plan.graph_id = "graph-core";
    compiler::PlanNode source;
    source.node_id = "source";
    compiler::PlanNode sink;
    sink.node_id = "sink";
    plan.nodes = {source, sink};
    plan.topological_order = {"source", "sink"};
    return plan;
}

}  // namespace

TEST_CASE("RunSnapshotComparator: ignores timestamps and node ordering by default",
          "[unit][provenance][core]") {
    auto expected = snapshot_fixture();
    auto actual = expected;
    actual.metadata.started_unix_millis = 999;
    actual.metadata.finished_unix_millis = 1000;
    actual.nodes[0].finished_unix_millis = 1000;
    actual.cache_records[0].timestamp_unix_millis = 1000;
    std::reverse(actual.nodes.begin(), actual.nodes.end());

    const auto comparison = compare_run_snapshots(expected, actual);

    REQUIRE(comparison.equal());
}

TEST_CASE("RunSnapshotComparator: detects lifecycle and cache fact drift",
          "[unit][provenance][core][defensive]") {
    auto expected = snapshot_fixture();
    auto actual = expected;
    actual.nodes[0].skipped_by_cache = false;
    actual.cache_records[0].cache_key = "cache:changed";

    const auto comparison = compare_run_snapshots(expected, actual);

    REQUIRE_FALSE(comparison.equal());
    REQUIRE_FALSE(comparison.differences.empty());
}

TEST_CASE("RunSnapshotConsistency: validates ExecutionResult and plan node coverage",
          "[unit][provenance][core]") {
    auto snapshot = snapshot_fixture();
    runtime::ExecutionResult execution;
    execution.total_tasks = 2;
    execution.succeeded = 1;
    execution.skipped_by_cache = 1;
    execution.all_succeeded = true;

    const auto diagnostics = validate_run_snapshot_consistency(plan_fixture(),
                                                               execution,
                                                               snapshot);

    REQUIRE(diagnostics.empty());
}

TEST_CASE("RunSnapshotConsistency: rejects missing node and wrong status count",
          "[unit][provenance][core][defensive]") {
    auto snapshot = snapshot_fixture();
    snapshot.nodes.pop_back();
    runtime::ExecutionResult execution;
    execution.total_tasks = 2;
    execution.succeeded = 2;
    execution.all_succeeded = true;

    const auto diagnostics = validate_run_snapshot_consistency(plan_fixture(),
                                                               execution,
                                                               snapshot);

    REQUIRE_FALSE(diagnostics.empty());
}
