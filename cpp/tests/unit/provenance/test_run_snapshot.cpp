/// @file test_run_snapshot.cpp
/// @brief M11 RunSnapshot provenance tests.

#include "openocean/diagnostics/diagnostic_sink.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

using namespace openocean;
using namespace openocean::provenance;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_runsnapshot_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

runtime::ExecutionEvent make_event(runtime::ExecutionEvent::Type type,
                                   runtime::TaskId task_id,
                                   std::string node_id = {},
                                   std::string message = {}) {
    runtime::ExecutionEvent event{};
    event.type = type;
    event.task_id = task_id;
    event.run_id = "run-1";
    event.graph_id = "graph-A";
    event.plan_id = "plan-A";
    event.node_id = std::move(node_id);
    if (!event.node_id.empty()) {
        event.manifest_node_id = "manifest." + event.node_id;
        event.plugin_id = "openocean.mock.pipeline";
        event.schema_id = "schema.signal.v1";
        event.type_id = "SignalFrame";
        event.adapter_id = "adapter.default";
        event.dataset_mapping_id = "mapping.default";
        event.node_name = event.node_id + " node";
    }
    event.message = std::move(message);
    event.timestamp = std::chrono::system_clock::time_point{
        std::chrono::milliseconds{1000 + static_cast<long long>(task_id)}
    };
    return event;
}

const NodeExecutionRecord* find_node(const RunSnapshot& snapshot, std::string_view node_id) {
    for (const auto& node : snapshot.nodes) {
        if (node.node_id == node_id) return &node;
    }
    return nullptr;
}

RunSnapshot successful_snapshot() {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunStarted, 0, {}, "pipeline-workflow"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskStarted, 1, "source"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskCompleted, 1, "source"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunCompleted, 0));
    return builder.finish();
}

}  // namespace

TEST_CASE("RunSnapshotBuilder: records successful run events and cache hits", "[unit][provenance]") {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");

    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunStarted, 0, {}, "pipeline-workflow"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskStarted, 1, "source"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskSkippedByCache,
                                    2,
                                    "processor",
                                    "processor@runtime-test:abc123"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskCompleted, 1, "source"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunCompleted, 0));

    const auto snapshot = builder.finish();

    REQUIRE(snapshot.metadata.schema_version == kRunSnapshotSchemaVersion);
    REQUIRE(snapshot.metadata.run_id == "run-1");
    REQUIRE(snapshot.metadata.graph_id == "graph-A");
    REQUIRE(snapshot.metadata.plan_id == "plan-A");
    REQUIRE(snapshot.metadata.workflow_name == "pipeline-workflow");
    REQUIRE(snapshot.metadata.outcome == RunOutcome::kSucceeded);

    const auto* source = find_node(snapshot, "source");
    REQUIRE(source != nullptr);
    REQUIRE(source->started);
    REQUIRE(source->completed);
    REQUIRE_FALSE(source->failed);

    const auto* processor = find_node(snapshot, "processor");
    REQUIRE(processor != nullptr);
    REQUIRE(processor->skipped_by_cache);
    REQUIRE(processor->completed);
    REQUIRE(processor->cache_key == "processor@runtime-test:abc123");

    REQUIRE(snapshot.cache_records.size() == 1);
    REQUIRE(snapshot.cache_records[0].node_id == "processor");
    REQUIRE(snapshot.cache_records[0].cache_key == "processor@runtime-test:abc123");
    REQUIRE(snapshot.cache_records[0].outcome == "hit");
}

TEST_CASE("RunSnapshotBuilder keeps nested instances separate when task ids repeat",
          "[unit][provenance][nested]") {
    RunSnapshotBuilder builder("run-1", "outer-graph", "outer-plan");
    auto first = make_event(runtime::ExecutionEvent::Type::kTaskStarted, 1, "frame-1::node");
    first.graph_id = "callable-asset";
    first.plan_id = "language.callable-asset";
    builder.record_event(first);
    auto second = first;
    second.node_id = "frame-2::node";
    builder.record_event(second);
    first.type = runtime::ExecutionEvent::Type::kTaskFailed;
    first.message = "first instance failed";
    builder.record_event(first);
    second.type = runtime::ExecutionEvent::Type::kTaskCompleted;
    builder.record_event(second);
    const auto snapshot = builder.finish();
    REQUIRE(snapshot.metadata.graph_id == "outer-graph");
    REQUIRE(snapshot.metadata.plan_id == "outer-plan");
    REQUIRE(snapshot.nodes.size() == 2);
    REQUIRE(find_node(snapshot, "frame-1::node")->failed);
    REQUIRE_FALSE(find_node(snapshot, "frame-1::node")->completed);
    REQUIRE(find_node(snapshot, "frame-2::node")->completed);
    REQUIRE_FALSE(find_node(snapshot, "frame-2::node")->failed);
    const nlohmann::json serialized = snapshot;
    REQUIRE(serialized.get<RunSnapshot>() == snapshot);
}

TEST_CASE("RunSnapshotBuilder: records failed run diagnostics", "[unit][provenance]") {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunStarted, 0, {}, "pipeline-workflow"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskFailed,
                                    1,
                                    "source",
                                    "runtime cache restore failed"));

    diagnostics::DiagnosticSink sink;
    auto diagnostic = diagnostics::Diagnostic::error("OO-RUNTIME-CACHE-RESTORE-001",
                                                     "runtime cache restore failed");
    diagnostic.run_id = "run-1";
    diagnostic.node_id = "source";
    diagnostic.field_path = "cache.runtime";
    diagnostic.asset_id = "nested-asset";
    diagnostic.call_site_path = "root/first/second";
    diagnostic.suggestion = "Ignore the corrupt cache entry and execute the node.";
    sink.emit(std::move(diagnostic));

    builder.record_diagnostics(sink);
    const auto snapshot = builder.finish();

    REQUIRE(snapshot.metadata.outcome == RunOutcome::kFailed);
    REQUIRE(snapshot.diagnostics.size() == 1);
    REQUIRE(snapshot.diagnostics[0].severity == diagnostics::Severity::kError);
    REQUIRE(snapshot.diagnostics[0].code == "OO-RUNTIME-CACHE-RESTORE-001");
    REQUIRE(snapshot.diagnostics[0].node_id == "source");
    REQUIRE(snapshot.diagnostics[0].asset_id == "nested-asset");
    REQUIRE(snapshot.diagnostics[0].call_site_path == "root/first/second");
    const nlohmann::json serialized = snapshot;
    REQUIRE(serialized.get<RunSnapshot>() == snapshot);
    auto legacy = nlohmann::json(snapshot.diagnostics[0]);
    legacy.erase("asset_id");
    legacy.erase("call_site_path");
    const auto legacy_record = legacy.get<DiagnosticRecord>();
    REQUIRE(legacy_record.asset_id.empty());
    REQUIRE(legacy_record.call_site_path.empty());
    REQUIRE(legacy_record.node_id == "source");

    const auto* source = find_node(snapshot, "source");
    REQUIRE(source != nullptr);
    REQUIRE(source->failed);
    REQUIRE(source->message == "runtime cache restore failed");
}

TEST_CASE("RunSnapshotBuilder: records paused lifecycle outcome",
          "[unit][provenance][lifecycle]") {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunStarted, 0, {}, "paused-workflow"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskStarted, 1, "source"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskCompleted, 1, "source"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunPaused,
                                    0,
                                    {},
                                    "operator pause"));

    const auto snapshot = builder.finish();

    REQUIRE(snapshot.metadata.outcome == RunOutcome::kPaused);
    REQUIRE(snapshot.attributes.at("lifecycle.pause.reason") == "operator pause");
    REQUIRE(to_string(snapshot.metadata.outcome) == std::string_view("paused"));
    REQUIRE(run_outcome_from_string("paused") == RunOutcome::kPaused);

    nlohmann::json encoded = snapshot;
    auto decoded = encoded.get<RunSnapshot>();
    REQUIRE(decoded.metadata.outcome == RunOutcome::kPaused);
    REQUIRE(decoded.attributes.at("lifecycle.pause.reason") == "operator pause");
}

TEST_CASE("RunSnapshotBuilder: records resume skipped nodes without cache records",
          "[unit][provenance][lifecycle]") {
    RunSnapshotBuilder builder("run-resume", "graph-A", "plan-A");
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunStarted, 0, {}, "resume-workflow"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskSkippedByResume,
                                    1,
                                    "source",
                                    "checkpoint-1"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskStarted, 2, "sink"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskCompleted, 2, "sink"));
    builder.record_event(make_event(runtime::ExecutionEvent::Type::kRunCompleted, 0));

    const auto snapshot = builder.finish();

    REQUIRE(snapshot.metadata.outcome == RunOutcome::kSucceeded);
    const auto* source = find_node(snapshot, "source");
    REQUIRE(source != nullptr);
    REQUIRE(source->completed);
    REQUIRE(source->skipped_by_resume);
    REQUIRE_FALSE(source->skipped_by_cache);
    REQUIRE(source->attributes.at("resume.skipped") == "true");
    REQUIRE(source->attributes.at("resume.checkpoint_id") == "checkpoint-1");
    REQUIRE(snapshot.cache_records.empty());

    nlohmann::json encoded = snapshot;
    auto decoded = encoded.get<RunSnapshot>();
    const auto* decoded_source = find_node(decoded, "source");
    REQUIRE(decoded_source != nullptr);
    REQUIRE(decoded_source->skipped_by_resume);
}

TEST_CASE("RunSnapshotBuilder: redacts sensitive environment fields", "[unit][provenance]") {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");

    builder.set_environment_value("PATH", "D:/msys64/ucrt64/bin");
    builder.set_environment_value("API_TOKEN", "secret-token-value");
    builder.set_environment_value("db_password", "plaintext-password");
    builder.set_environment_value("service_secret", "classified");
    const auto snapshot = builder.finish();

    REQUIRE(snapshot.environment.values.at("PATH") == "D:/msys64/ucrt64/bin");
    REQUIRE(snapshot.environment.values.at("API_TOKEN") == "<redacted>");
    REQUIRE(snapshot.environment.values.at("db_password") == "<redacted>");
    REQUIRE(snapshot.environment.values.at("service_secret") == "<redacted>");
}

TEST_CASE("RunSnapshot: JSON round-trip preserves schema and records", "[unit][provenance]") {
    auto snapshot = successful_snapshot();
    snapshot.inputs.push_back(InputDigest{
        "input-1", "source", "samples", "sha256:input", "application/json",
        "schema.signal.v1", 128, ""
    });
    snapshot.outputs.push_back(OutputDigest{
        "output-1", "processor", "processed", "sha256:output", "application/json",
        "schema.result.v1", 256, "artifacts/processed.json"
    });

    nlohmann::json json = snapshot;
    auto parsed = json.get<RunSnapshot>();

    REQUIRE(json["schema_version"].get<std::uint32_t>() == kRunSnapshotSchemaVersion);
    REQUIRE(parsed == snapshot);
}

TEST_CASE("ProvenanceWriter: writes and reads snapshots atomically", "[unit][provenance]") {
    TempRoot temp;
    ProvenanceWriter writer;
    const auto snapshot = successful_snapshot();
    const auto output_path = temp.path / "run_snapshot.json";

    REQUIRE(writer.write_json(snapshot, output_path).ok());

    auto read = writer.read_json(output_path);
    REQUIRE(read.ok());
    REQUIRE(read.value() == snapshot);

    const auto missing_parent = temp.path / "missing" / "run_snapshot.json";
    REQUIRE(writer.write_json(snapshot, missing_parent).is_error());

    const auto bad_json = temp.path / "bad.json";
    {
        std::ofstream file(bad_json, std::ios::binary);
        file << "{not-json";
    }
    auto bad_read = writer.read_json(bad_json);
    REQUIRE(bad_read.is_error());
}

TEST_CASE("ProvenanceWriter: rejects incomplete or incompatible snapshots", "[unit][provenance]") {
    TempRoot temp;
    ProvenanceWriter writer;

    auto missing_run_id = successful_snapshot();
    missing_run_id.metadata.run_id.clear();
    REQUIRE(writer.write_json(missing_run_id, temp.path / "missing_run.json").is_error());

    auto wrong_schema = successful_snapshot();
    wrong_schema.metadata.schema_version = kRunSnapshotSchemaVersion + 1;
    REQUIRE(writer.write_json(wrong_schema, temp.path / "wrong_schema.json").is_error());

    nlohmann::json bad_version = successful_snapshot();
    bad_version["schema_version"] = kRunSnapshotSchemaVersion + 1;
    const auto bad_version_path = temp.path / "bad_version.json";
    {
        std::ofstream file(bad_version_path, std::ios::binary);
        file << bad_version.dump();
    }
    REQUIRE(writer.read_json(bad_version_path).is_error());

    nlohmann::json legacy = successful_snapshot();
    legacy["schema_version"] = 1;
    legacy["metadata"]["schema_version"] = 1;
    legacy.erase("simulation");
    const auto legacy_path = temp.path / "legacy_v1.json";
    {
        std::ofstream file(legacy_path, std::ios::binary);
        file << legacy.dump();
    }
    auto migrated = writer.read_json(legacy_path);
    REQUIRE(migrated.ok());
    CHECK(migrated.value().metadata.schema_version == kRunSnapshotSchemaVersion);
    CHECK_FALSE(migrated.value().simulation.has_value());
}

TEST_CASE("RunSnapshot v2 preserves structured simulation summary", "[unit][provenance][simulation]") {
    auto snapshot = successful_snapshot();
    snapshot.simulation = SimulationSnapshotSummary{
        .state = "paused",
        .processed_events = 3,
        .emitted_events = 2,
        .pending_events = 1,
        .current_time_ns = 25,
        .checkpoint_path = "run.oockpt",
        .external_event_log_path = "run.ooevents",
        .external_event_log_digest = "digest"};
    const nlohmann::json encoded = snapshot;
    auto decoded = encoded.get<RunSnapshot>();
    REQUIRE(decoded.simulation.has_value());
    CHECK(decoded.simulation->current_time_ns == 25);
    CHECK(decoded.simulation->checkpoint_path == "run.oockpt");
}

TEST_CASE("RunSnapshotBuilder: out-of-order node events remain auditable", "[unit][provenance]") {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");

    builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskCompleted, 7, "late-node"));
    const auto snapshot = builder.finish();

    const auto* late_node = find_node(snapshot, "late-node");
    REQUIRE(late_node != nullptr);
    REQUIRE_FALSE(late_node->started);
    REQUIRE(late_node->completed);
    REQUIRE(snapshot.metadata.outcome == RunOutcome::kSucceeded);
}

TEST_CASE("RunSnapshotBuilder: concurrent event recording keeps node records intact", "[unit][provenance]") {
    RunSnapshotBuilder builder("run-1", "graph-A", "plan-A");
    constexpr int kThreadCount = 4;
    constexpr int kNodesPerThread = 8;

    std::vector<std::thread> threads;
    threads.reserve(kThreadCount);
    for (int thread_index = 0; thread_index < kThreadCount; ++thread_index) {
        threads.emplace_back([&, thread_index]() {
            for (int node_index = 0; node_index < kNodesPerThread; ++node_index) {
                const auto task_id = static_cast<runtime::TaskId>(
                    100 + thread_index * kNodesPerThread + node_index);
                const auto node_id = "node-" + std::to_string(task_id);
                builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskStarted,
                                                task_id,
                                                node_id));
                builder.record_event(make_event(runtime::ExecutionEvent::Type::kTaskCompleted,
                                                task_id,
                                                node_id));
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    const auto snapshot = builder.finish();
    REQUIRE(snapshot.nodes.size() == static_cast<std::size_t>(kThreadCount * kNodesPerThread));
    for (const auto& node : snapshot.nodes) {
        REQUIRE(node.started);
        REQUIRE(node.completed);
        REQUIRE_FALSE(node.failed);
    }
}
