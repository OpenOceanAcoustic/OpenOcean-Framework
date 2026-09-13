#include "openocean/provenance/run_snapshot_comparator.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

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

TEST_CASE("RunSnapshotConsistency validates internal sources without adding them to outer counters",
          "[unit][provenance][nested][defensive]") {
    auto plan = plan_fixture();
    compiler::CompiledCallable callable;
    callable.asset_id = "child";
    callable.asset_digest = "child-v1";
    compiler::PlanNode source;
    source.node_id = "work";
    source.manifest_node_id = "Work";
    source.plugin_id = "test.work";
    source.plugin_version = "1.0.0";
    callable.nodes.push_back(source);
    plan.language.callables.push_back(callable);
    auto snapshot = snapshot_fixture();
    NodeExecutionRecord internal;
    internal.node_id = "frame::work";
    internal.manifest_node_id = source.manifest_node_id;
    internal.plugin_id = source.plugin_id;
    internal.started = true;
    internal.completed = true;
    internal.attributes = {{"language.asset_id", "child"}, {"language.asset_digest", "child-v1"},
        {"language.frame_id", "frame"}, {"language.source_node_id", "work"},
        {"language.call_site_path", "graph-core/source"}, {"version_lock.plugin_version", "1.0.0"}};
    snapshot.nodes.push_back(internal);
    runtime::ExecutionResult execution;
    execution.total_tasks = 2;
    execution.succeeded = 1;
    execution.skipped_by_cache = 1;
    execution.all_succeeded = true;
    REQUIRE(matches_nested_snapshot_source(plan, internal));
    REQUIRE(validate_run_snapshot_consistency(plan, execution, snapshot).empty());
    SECTION("changed source digest") { snapshot.nodes.back().attributes["language.asset_digest"] = "changed"; }
    SECTION("unknown source") { snapshot.nodes.back().attributes["language.source_node_id"] = "absent"; }
    SECTION("wrong frame identity") { snapshot.nodes.back().node_id = "unrelated"; }
    SECTION("wrong plugin version") { snapshot.nodes.back().attributes["version_lock.plugin_version"] = "2.0.0"; }
    REQUIRE_FALSE(matches_nested_snapshot_source(plan, snapshot.nodes.back()));
    const auto diagnostics = validate_run_snapshot_consistency(plan, execution, snapshot);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-SNAPSHOT-CONSISTENCY-007";
    }));
}

TEST_CASE("RunSnapshotComparator: strict mode detects timestamp and fact drift",
          "[unit][provenance][core][defensive]") {
    auto expected = snapshot_fixture();
    auto actual = expected;
    actual.metadata.started_unix_millis = 999;
    actual.environment.values["os"] = "different-os";
    actual.attributes["plan_digest"] = "changed";

    DiagnosticRecord diagnostic;
    diagnostic.code = "OO-TEST";
    diagnostic.message = "diagnostic changed";
    diagnostic.node_id = "source";
    actual.diagnostics.push_back(diagnostic);

    InputDigest input;
    input.node_id = "source";
    input.pin_id = "input";
    input.id = "input-digest";
    input.digest = "sha256:input";
    actual.inputs.push_back(input);

    OutputDigest output;
    output.node_id = "source";
    output.pin_id = "output";
    output.id = "output-digest";
    output.digest = "sha256:output";
    actual.outputs.push_back(output);

    RunSnapshotCompareOptions options;
    options.ignore_timestamps = false;
    const auto comparison = compare_run_snapshots(expected, actual, options);

    REQUIRE_FALSE(comparison.equal());
    REQUIRE(std::find(comparison.differences.begin(),
                      comparison.differences.end(),
                      "metadata") != comparison.differences.end());
    REQUIRE(std::find(comparison.differences.begin(),
                      comparison.differences.end(),
                      "environment") != comparison.differences.end());
    REQUIRE(std::find(comparison.differences.begin(),
                      comparison.differences.end(),
                      "diagnostics") != comparison.differences.end());
    REQUIRE(std::find(comparison.differences.begin(),
                      comparison.differences.end(),
                      "inputs") != comparison.differences.end());
    REQUIRE(std::find(comparison.differences.begin(),
                      comparison.differences.end(),
                      "outputs") != comparison.differences.end());
    REQUIRE(std::find(comparison.differences.begin(),
                      comparison.differences.end(),
                      "attributes") != comparison.differences.end());
}

TEST_CASE("RunSnapshotConsistency: detects duplicate nodes, missing lifecycle, and outcome drift",
          "[unit][provenance][core][defensive]") {
    auto snapshot = snapshot_fixture();
    snapshot.nodes.push_back(snapshot.nodes.front());
    snapshot.nodes.front().completed = false;
    snapshot.nodes.front().skipped_by_cache = false;
    snapshot.nodes.front().attributes.clear();
    snapshot.metadata.outcome = RunOutcome::kSucceeded;

    runtime::ExecutionResult execution;
    execution.total_tasks = 2;
    execution.failed = 1;
    execution.cancelled = 1;
    execution.skipped_by_resume = 1;
    execution.paused = 1;

    const auto diagnostics = validate_run_snapshot_consistency(plan_fixture(),
                                                               execution,
                                                               snapshot);
    REQUIRE_FALSE(diagnostics.empty());

    std::vector<std::string> codes;
    for (const auto& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
        REQUIRE(diagnostic.run_id == "run-core");
    }
    REQUIRE(std::find(codes.begin(), codes.end(), "OO-SNAPSHOT-CONSISTENCY-003") !=
            codes.end());
    REQUIRE(std::find(codes.begin(), codes.end(), "OO-SNAPSHOT-CONSISTENCY-006") !=
            codes.end());
    REQUIRE(std::find(codes.begin(), codes.end(), "OO-SNAPSHOT-CONSISTENCY-011") !=
            codes.end());
    REQUIRE(std::find(codes.begin(), codes.end(), "OO-SNAPSHOT-CONSISTENCY-012") !=
            codes.end());
    REQUIRE(std::find(codes.begin(), codes.end(), "OO-SNAPSHOT-CONSISTENCY-014") !=
            codes.end());
    REQUIRE(std::find(codes.begin(), codes.end(), "OO-SNAPSHOT-CONSISTENCY-021") !=
            codes.end());
}
