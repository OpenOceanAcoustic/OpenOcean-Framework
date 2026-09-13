#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>

#include "openocean/runtime/run_context.hpp"
#include "openocean/trace/trace_recorder.hpp"

namespace runtime = openocean::runtime;
namespace trace = openocean::trace;

TEST_CASE("RunContext converts execution events into structured trace events",
          "[trace][runtime][unit]") {
    const auto path =
        std::filesystem::temp_directory_path() /
        ("openocean-runtime-trace-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".ootrace");
    trace::TraceSessionConfig config;
    config.output_path = path;
    auto recorder = std::make_shared<trace::TraceRecorder>(config);

    runtime::RunContext context("run-ctx-trace", "trace-workflow");
    context.set_trace_recorder(recorder);

    runtime::ExecutionEvent event;
    event.type = runtime::ExecutionEvent::Type::kTaskSkippedByCache;
    event.task_id = 9;
    event.run_id = "run-ctx-trace";
    event.graph_id = "graph-a";
    event.plan_id = "plan-a";
    event.node_id = "node-a";
    event.plugin_id = "plugin-a";
    event.message = "cache-key-a";
    context.merge_node_provenance_attributes("node-a", {{"language.frame_id", "frame-A"},
                                                        {"language.asset_id", "asset-C"},
                                                        {"language.call_site_path", "A/B/C"}});
    context.emit_event(event);

    trace::TraceEvent process_event;
    process_event.channel = trace::TraceChannel::kProcess;
    process_event.importance = trace::TraceImportance::kTelemetry;
    process_event.name = "worker.health";
    process_event.node_id = "node-a";
    process_event.attributes["worker_id"] = "worker-1";
    REQUIRE(context.record_trace_event(std::move(process_event)).ok());

    REQUIRE(context.finalize_trace().ok());
    REQUIRE(context.trace_summary().has_value());
    auto artifact = trace::read_trace_artifact(path);
    REQUIRE(artifact.ok());
    REQUIRE(artifact.value().events.size() == 2);
    REQUIRE(artifact.value().events[0].channel == trace::TraceChannel::kCache);
    REQUIRE(artifact.value().events[0].importance == trace::TraceImportance::kAuditCritical);
    REQUIRE(artifact.value().events[0].name == "cache.hit");
    REQUIRE(artifact.value().events[0].attributes.at("task_id") == "9");
    REQUIRE(artifact.value().events[0].attributes.at("cache_key") == "cache-key-a");
    REQUIRE(artifact.value().events[0].attributes.at("plugin_id") == "plugin-a");
    REQUIRE(artifact.value().events[0].attributes.at("language.frame_id") == "frame-A");
    REQUIRE(artifact.value().events[0].attributes.at("language.asset_id") == "asset-C");
    REQUIRE(artifact.value().events[0].attributes.at("language.call_site_path") == "A/B/C");
    REQUIRE(artifact.value().events[1].channel == trace::TraceChannel::kProcess);
    REQUIRE(artifact.value().events[1].run_id == "run-ctx-trace");
    REQUIRE(artifact.value().events[1].attributes.at("worker_id") == "worker-1");

    std::filesystem::remove(path);
}
