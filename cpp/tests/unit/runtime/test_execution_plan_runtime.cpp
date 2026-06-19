/// @file test_execution_plan_runtime.cpp
/// @brief M06 Runtime tests for executing M05 ExecutionPlan v0.

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

using namespace openocean;
using namespace openocean::compiler;
using namespace openocean::runtime;

namespace {

PlanPinContract pin(std::string id, std::string schema, std::string type) {
    PlanPinContract p;
    p.pin_id = std::move(id);
    p.schema_id = std::move(schema);
    p.type_id = std::move(type);
    return p;
}

PlanNode node(std::string id, std::string manifest_id) {
    PlanNode n;
    n.node_id = std::move(id);
    n.manifest_node_id = std::move(manifest_id);
    n.plugin_id = "openocean.mock.sonar";
    n.contract_version = 1;
    return n;
}

PlanEdge edge(std::string id,
              std::string from_node,
              std::string from_pin,
              std::string to_node,
              std::string to_pin) {
    PlanEdge e;
    e.edge_id = std::move(id);
    e.from_node_id = std::move(from_node);
    e.from_pin_id = std::move(from_pin);
    e.to_node_id = std::move(to_node);
    e.to_pin_id = std::move(to_pin);
    e.schema_id = "Signal";
    e.from_type_id = "signal.ArrayTimeSeries";
    e.to_type_id = "processing.ArrayTimeSeries.required";
    return e;
}

ExecutionPlan linear_plan() {
    ExecutionPlan plan;
    plan.id = "plan-passive-sonar";
    plan.graph_id = "graph-passive-sonar";

    auto source = node("manual_source", "ManualSource");
    source.adapter_id = "source_csv_adapter";
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    auto synth = node("time_domain_synthesizer", "TimeDomainImpulseSynthesizer");
    synth.inputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));
    synth.outputs.push_back(pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    auto beamformer = node("beamformer", "Beamformer");
    beamformer.inputs.push_back(pin("array_timeseries", "ArrayTimeSeries",
                                    "processing.ArrayTimeSeries.required"));
    beamformer.outputs.push_back(pin("doa_estimate", "ProcessingResult", "signal.ProcessingResult.doa"));

    plan.nodes = {source, synth, beamformer};
    plan.edges.push_back(edge("e_source_to_synth", "manual_source", "source",
                              "time_domain_synthesizer", "source"));
    plan.edges.push_back(edge("e_synth_to_beamformer", "time_domain_synthesizer",
                              "array_timeseries", "beamformer", "array_timeseries"));
    plan.topological_order = {"manual_source", "time_domain_synthesizer", "beamformer"};
    return plan;
}

bool has_event(const std::vector<ExecutionEvent>& events,
               ExecutionEvent::Type type,
               std::string_view node_id) {
    return std::any_of(events.begin(), events.end(), [&](const auto& event) {
        return event.type == type && event.node_id == node_id;
    });
}

}  // namespace

TEST_CASE("DAGExecutor: executes M05 ExecutionPlan with registered executors", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::vector<std::string> order;
    std::atomic<bool> synth_saw_source{false};
    std::atomic<bool> beamformer_saw_signal{false};

    const bool source_registered = registry.register_executor("ManualSource", [&](const PlanNode& n, RunContext& ctx) {
        order.push_back(n.node_id);
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1, 2, 3});
    });
    REQUIRE(source_registered);
    const bool synth_registered = registry.register_executor("TimeDomainImpulseSynthesizer", [&](const PlanNode& n, RunContext& ctx) {
        synth_saw_source.store(ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState"));
        order.push_back(n.node_id);
        ctx.put_data(n.node_id, "array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries", {4});
    });
    REQUIRE(synth_registered);
    const bool beamformer_registered = registry.register_executor("Beamformer", [&](const PlanNode& n, RunContext& ctx) {
        beamformer_saw_signal.store(ctx.has_data("time_domain_synthesizer", "array_timeseries", "ArrayTimeSeries",
                                                 "signal.ArrayTimeSeries"));
        order.push_back(n.node_id);
    });
    REQUIRE(beamformer_registered);
    executor.set_node_executor_registry(&registry);

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-m06", "passive-sonar");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });

    auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.succeeded == 3);
    REQUIRE(result.failed == 0);
    REQUIRE(result.cancelled == 0);
    REQUIRE(result.all_succeeded);
    REQUIRE(synth_saw_source.load());
    REQUIRE(beamformer_saw_signal.load());
    REQUIRE(order == std::vector<std::string>{"manual_source", "time_domain_synthesizer", "beamformer"});
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskStarted, "manual_source"));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "beamformer"));
    REQUIRE(events.front().run_id == "run-m06");
    REQUIRE(events.front().graph_id == "graph-passive-sonar");
    REQUIRE(events[1].adapter_id == "source_csv_adapter");
    REQUIRE(events[1].dataset_mapping_id == "source_csv_mapping_v1");
}

TEST_CASE("DAGExecutor: rejects ExecutionPlan with missing executor", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {}));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-missing-executor", "bad");
    auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    auto diagnostics = ctx.diagnostic_sink().collect_for_node("time_domain_synthesizer");
    REQUIRE(diagnostics.size() == 1);
    REQUIRE(diagnostics[0].code == "OO-RUNTIME-EXECUTOR-001");
}

TEST_CASE("DAGExecutor: rejects malformed ExecutionPlan before scheduling", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    executor.set_node_executor_registry(&registry);

    SECTION("empty plan") {
        RunContext ctx("run-empty-plan", "empty");
        ExecutionPlan plan;
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("missing topological order") {
        RunContext ctx("run-no-order", "bad");
        auto plan = linear_plan();
        plan.topological_order.clear();
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("edge references missing node") {
        RunContext ctx("run-bad-edge", "bad");
        auto plan = linear_plan();
        plan.edges[0].to_node_id = "missing";
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("edge references missing pin") {
        RunContext ctx("run-bad-pin", "bad");
        auto plan = linear_plan();
        plan.edges[0].from_pin_id = "missing_pin";
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
        auto diagnostics = ctx.diagnostic_sink().collect_for_node("manual_source");
        REQUIRE(diagnostics.size() == 1);
        REQUIRE(diagnostics[0].code == "OO-RUNTIME-PLAN-008");
    }
}

TEST_CASE("DAGExecutor: propagates ExecutionPlan node failure to downstream nodes", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<int> executed{0};

    const bool source_registered = registry.register_executor("ManualSource", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
    });
    REQUIRE(source_registered);
    const bool synth_registered = registry.register_executor("TimeDomainImpulseSynthesizer", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
        throw std::runtime_error("synthesis failed");
    });
    REQUIRE(synth_registered);
    const bool beamformer_registered = registry.register_executor("Beamformer", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
    });
    REQUIRE(beamformer_registered);
    executor.set_node_executor_registry(&registry);

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-fail-propagate", "passive-sonar");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });

    auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.succeeded == 1);
    REQUIRE(result.failed == 1);
    REQUIRE(result.cancelled == 1);
    REQUIRE(executed.load() == 2);
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskFailed, "time_domain_synthesizer"));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCancelled, "beamformer"));
}

TEST_CASE("DAGExecutor: skips cached ExecutionPlan node without executor", "[runtime][unit]") {
    DAGExecutor executor;
    RunContext ctx("run-cache", "cache");
    auto plan = linear_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"manual_source"};
    ctx.mark_cached_node("manual_source");

    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.skipped_by_cache == 1);
    REQUIRE(result.all_succeeded);
}

TEST_CASE("DAGExecutor: cancels ExecutionPlan before scheduling executors", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<int> executed{0};
    const bool registered = registry.register_executor("ManualSource", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
    });
    REQUIRE(registered);
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-pre-cancel", "cancel");
    ctx.request_cancel();
    auto plan = linear_plan();

    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.failed == 0);
    REQUIRE(result.cancelled == 3);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(executed.load() == 0);
}

TEST_CASE("NodeExecutorRegistry: rejects duplicate executors and can clear", "[runtime][unit]") {
    NodeExecutorRegistry registry;
    REQUIRE(registry.size() == 0);
    REQUIRE(registry.find_executor("ManualSource") == nullptr);
    REQUIRE_FALSE(registry.register_executor("", [](const PlanNode&, RunContext&) {}));
    REQUIRE_FALSE(registry.register_executor("ManualSource", {}));
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {}));
    REQUIRE_FALSE(registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {}));
    REQUIRE(registry.size() == 1);
    REQUIRE(registry.find_executor("ManualSource") != nullptr);
    registry.clear();
    REQUIRE(registry.size() == 0);
    REQUIRE(registry.find_executor("ManualSource") == nullptr);
}

TEST_CASE("RunContext: data store isolates canonical node pin contracts", "[runtime][unit]") {
    RunContext ctx("run-data", "data");
    ctx.put_data("node-a", "out", "SchemaA", "type.A", {1, 2});
    ctx.put_data("node-a", "out", "SchemaA", "type.B", {3});

    REQUIRE(ctx.has_data("node-a", "out", "SchemaA", "type.A"));
    REQUIRE(ctx.has_data("node-a", "out", "SchemaA", "type.B"));
    REQUIRE(ctx.get_data("node-a", "out", "SchemaA", "type.A").size() == 2);
    REQUIRE(ctx.get_data("node-a", "out", "SchemaA", "type.B").size() == 1);
    REQUIRE_FALSE(ctx.has_data("node-a", "out", "SchemaB", "type.A"));
}
