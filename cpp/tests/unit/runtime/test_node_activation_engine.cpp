#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <thread>

#include "openocean/debug/debug_controller.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/execution_context.hpp"
#include "openocean/runtime/node_activation_engine.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/trace/trace_recorder.hpp"

using namespace openocean;
using namespace openocean::blueprint;
using namespace openocean::compiler;
using namespace openocean::runtime;

namespace {

PlanPinContract pin(std::string id, PinKind kind = PinKind::kData) {
    PlanPinContract value;
    value.pin_id = std::move(id);
    value.kind = kind;
    if (kind == PinKind::kData) {
        value.schema_id = "test.schema.v1";
        value.type_id = "json";
    }
    return value;
}

RunContext::DataPayload payload(std::string text) { return {text.begin(), text.end()}; }

std::string text(const RunContext::DataPayload& value) { return {value.begin(), value.end()}; }

ExecutionPlan plan_with_action() {
    ExecutionPlan plan;
    plan.id = "activation.plan";
    plan.graph_id = "activation.graph";
    plan.version = 4;
    plan.execution_model = GraphExecutionModel::kHybridToken;
    plan.context_schema_version = 1;

    PlanNode source;
    source.node_id = "source";
    source.manifest_node_id = "Source";
    source.outputs.push_back(pin("out"));

    PlanNode action;
    action.node_id = "action";
    action.manifest_node_id = "Action";
    action.inputs.push_back(pin("in"));
    action.outputs.push_back(pin("out"));

    PlanEdge edge;
    edge.edge_id = "source-action";
    edge.from_node_id = "source";
    edge.from_pin_id = "out";
    edge.to_node_id = "action";
    edge.to_pin_id = "in";
    edge.kind = EdgeKind::kData;
    edge.schema_id = "test.schema.v1";
    edge.from_type_id = "json";
    edge.to_type_id = "json";
    edge.connection.resolution = PlanConnectionResolution::kDirectBinding;

    plan.nodes = {source, action};
    plan.edges = {edge};
    plan.topological_order = {"source", "action"};
    return plan;
}

ExecutionPlan plan_with_mapped_action() {
    auto plan = plan_with_action();
    plan.nodes[0].outputs[0].schema_id = "vendor.source.v1";
    plan.nodes[0].outputs[0].type_id = "vendor.source";
    plan.nodes[1].inputs[0].schema_id = "vendor.target.v1";
    plan.nodes[1].inputs[0].type_id = "vendor.target";

    auto& edge = plan.edges[0];
    edge.schema_id = "vendor.target.v1";
    edge.from_type_id = "vendor.source";
    edge.to_type_id = "vendor.target";
    edge.connection.resolution = PlanConnectionResolution::kDeclarativeMapping;
    edge.connection.upstream_schema_id = "vendor.source.v1";
    edge.connection.downstream_schema_id = "vendor.target.v1";
    contracts::FieldBinding binding;
    binding.target_field = "selected";
    binding.source = contracts::BindingSource::upstream_field("source", "value");
    edge.connection.field_bindings = {std::move(binding)};
    return plan;
}

}  // namespace

TEST_CASE("NodeActivationEngine commits declared outputs into the activation scope",
          "[runtime][activation]") {
    auto plan = plan_with_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "then");
    REQUIRE(context.ok());

    RunContext run("activation-success", "workflow");
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json", payload("input"));

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [](const PlanNode& node, RunContext& child) {
        const auto input = child.get_data(node.node_id, "in", "test.schema.v1", "json");
        child.put_data(node.node_id, "out", "test.schema.v1", "json", input);
    }));

    NodeActivationEngine engine(&registry, nullptr);
    const auto status = engine.execute(plan, plan.nodes[1], run, context.value(), "activation-1");
    REQUIRE(status.ok());
    REQUIRE(text(run.get_data(context.value(), "action", "out", "test.schema.v1", "json")) ==
            "input");
}

TEST_CASE("NodeActivationEngine rolls back legacy executor output on failure",
          "[runtime][activation][defensive]") {
    auto plan = plan_with_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "else");
    REQUIRE(context.ok());

    RunContext run("activation-failure", "workflow");
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json", payload("input"));

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [](const PlanNode& node, RunContext& child) {
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("partial"));
        throw std::runtime_error("executor failed after writing output");
    }));

    NodeActivationEngine engine(&registry, nullptr);
    const auto status = engine.execute(plan, plan.nodes[1], run, context.value(), "activation-2");
    REQUIRE_FALSE(status.ok());
    REQUIRE_FALSE(run.has_data(context.value(), "action", "out", "test.schema.v1", "json"));
}

TEST_CASE("NodeActivationEngine materializes mapped inputs across distinct schemas",
          "[runtime][activation][mapping]") {
    auto plan = plan_with_mapped_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "then");
    REQUIRE(context.ok());

    RunContext run("activation-mapping", "workflow");
    const auto source_json = nlohmann::json{{"value", 7}}.dump();
    run.put_data(context.value(), "source", "out", "vendor.source.v1", "vendor.source",
                 payload(source_json));

    bool saw_mapped_value = false;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [&](const PlanNode& node, RunContext& child) {
        const auto input = child.get_data(node.node_id, "in", "vendor.target.v1", "vendor.target");
        const auto decoded = nlohmann::json::parse(text(input));
        saw_mapped_value = decoded.at("selected") == 7;
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("ok"));
    }));

    NodeActivationEngine engine(&registry, nullptr);
    const auto status =
        engine.execute(plan, plan.nodes[1], run, context.value(), "activation-mapping-1");
    REQUIRE(status.ok());
    REQUIRE(saw_mapped_value);
}

TEST_CASE("NodeActivationEngine preserves child executor trace events",
          "[runtime][activation][trace]") {
    auto plan = plan_with_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "trace");
    REQUIRE(context.ok());

    const auto trace_path =
        std::filesystem::temp_directory_path() /
        ("openocean-hybrid-activation-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".ootrace");
    trace::TraceSessionConfig trace_config;
    trace_config.output_path = trace_path;

    RunContext run("activation-trace", "workflow");
    run.set_trace_recorder(std::make_shared<trace::TraceRecorder>(trace_config));
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json", payload("input"));

    bool trace_recorded = false;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [&](const PlanNode& node, RunContext& child) {
        trace::TraceEvent event;
        event.channel = trace::TraceChannel::kProcess;
        event.importance = trace::TraceImportance::kAuditCritical;
        event.name = "process.worker.requested";
        event.node_id = node.node_id;
        trace_recorded = child.record_trace_event(std::move(event)).ok();
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("output"));
    }));

    NodeActivationEngine engine(&registry, nullptr);
    REQUIRE(engine.execute(plan, plan.nodes[1], run, context.value(), "activation-trace-1").ok());
    REQUIRE(trace_recorded);
    REQUIRE(run.finalize_trace().ok());
    const auto artifact = trace::read_trace_artifact(trace_path);
    REQUIRE(artifact.ok());
    REQUIRE(artifact.value().events.size() == 1);
    CHECK(artifact.value().events[0].channel == trace::TraceChannel::kProcess);
    CHECK(artifact.value().events[0].name == "process.worker.requested");
    CHECK(artifact.value().events[0].node_id == "action");
    std::filesystem::remove(trace_path);
}

TEST_CASE("NodeActivationEngine reports hybrid node boundaries to the debugger",
          "[runtime][activation][debug]") {
    using namespace std::chrono_literals;
    auto plan = plan_with_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "debug");
    REQUIRE(context.ok());

    debug::DebugSessionConfig config;
    config.debug_session_id = "hybrid-debug";
    config.run_id = "activation-debug";
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id = "before-action";
    breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.node_id = "action";
    config.breakpoints.push_back(std::move(breakpoint));
    auto controller_result = debug::DebugController::create(std::move(config));
    REQUIRE(controller_result.ok());
    auto controller = controller_result.value();
    REQUIRE(controller->start().ok());

    RunContext run("activation-debug", "workflow");
    run.set_debug_controller(controller);
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json", payload("input"));

    std::atomic<bool> executed{false};
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [&](const PlanNode& node, RunContext& child) {
        executed.store(true);
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("output"));
    }));

    NodeActivationEngine engine(&registry, nullptr);
    Status execution_status = Status::Ok();
    std::jthread worker([&] {
        execution_status =
            engine.execute(plan, plan.nodes[1], run, context.value(), "activation-debug-1");
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused;
         ++i) {
        std::this_thread::sleep_for(1ms);
    }
    REQUIRE(controller->status().state == debug::DebugSessionState::kPaused);
    CHECK(controller->status().boundary.node_id == "action");
    CHECK_FALSE(executed.load());
    REQUIRE(controller->continue_execution().ok());
    worker.join();
    REQUIRE(execution_status.ok());
    CHECK(executed.load());
}

TEST_CASE("Parent cancellation reaches active child and prevents output commit",
          "[runtime][performance][activation]") {
    const auto plan = plan_with_action();
    RunContext run("cancel-parent", "generic");
    RunContext other("unrelated", "generic");
    run.put_data("source", "out", "test.schema.v1", "json", payload("input"));
    bool child_observed = false;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [&](const PlanNode& node, RunContext& child) {
        run.request_cancel();
        child_observed = child.cancellation_token().is_cancelled();
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("uncommitted"));
    }));
    NodeActivationEngine engine(&registry, nullptr);
    const auto status =
        engine.execute(plan, plan.nodes[1], run, ContextAddress::root(), "cancel-activation");
    REQUIRE(child_observed);
    REQUIRE_FALSE(status.ok());
    REQUIRE(status.code() == ErrorCode::kCancelled);
    REQUIRE_FALSE(run.has_data("action", "out", "test.schema.v1", "json"));
    REQUIRE(run.has_data("source", "out", "test.schema.v1", "json"));
    REQUIRE_FALSE(other.cancellation_token().is_cancelled());
}
