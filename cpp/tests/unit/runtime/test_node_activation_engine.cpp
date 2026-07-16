#include "openocean/runtime/node_activation_engine.hpp"

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/execution_context.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/debug/debug_controller.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>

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

RunContext::DataPayload payload(std::string text) {
    return {text.begin(), text.end()};
}

std::string text(const RunContext::DataPayload& value) {
    return {value.begin(), value.end()};
}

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

}  // namespace

TEST_CASE("NodeActivationEngine commits declared outputs into the activation scope",
          "[runtime][activation]") {
    auto plan = plan_with_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "then");
    REQUIRE(context.ok());

    RunContext run("activation-success", "workflow");
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json",
                 payload("input"));

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [](const PlanNode& node, RunContext& child) {
        const auto input = child.get_data(node.node_id, "in", "test.schema.v1", "json");
        child.put_data(node.node_id, "out", "test.schema.v1", "json", input);
    }));

    NodeActivationEngine engine(&registry, nullptr);
    const auto status = engine.execute(plan, plan.nodes[1], run, context.value(), "activation-1");
    REQUIRE(status.ok());
    REQUIRE(text(run.get_data(context.value(), "action", "out",
                              "test.schema.v1", "json")) == "input");
}

TEST_CASE("NodeActivationEngine rolls back legacy executor output on failure",
          "[runtime][activation][defensive]") {
    auto plan = plan_with_action();
    const auto context = ContextAddress::root().child(ContextSegmentKind::kBranch, "else");
    REQUIRE(context.ok());

    RunContext run("activation-failure", "workflow");
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json",
                 payload("input"));

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [](const PlanNode& node, RunContext& child) {
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("partial"));
        throw std::runtime_error("executor failed after writing output");
    }));

    NodeActivationEngine engine(&registry, nullptr);
    const auto status = engine.execute(plan, plan.nodes[1], run, context.value(), "activation-2");
    REQUIRE_FALSE(status.ok());
    REQUIRE_FALSE(run.has_data(context.value(), "action", "out",
                               "test.schema.v1", "json"));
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
    run.put_data(context.value(), "source", "out", "test.schema.v1", "json",
                 payload("input"));

    std::atomic<bool> executed{false};
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Action", [&](const PlanNode& node, RunContext& child) {
        executed.store(true);
        child.put_data(node.node_id, "out", "test.schema.v1", "json", payload("output"));
    }));

    NodeActivationEngine engine(&registry, nullptr);
    Status execution_status = Status::Ok();
    std::jthread worker([&] {
        execution_status = engine.execute(
            plan, plan.nodes[1], run, context.value(), "activation-debug-1");
    });
    for (int i = 0; i < 100 &&
         controller->status().state != debug::DebugSessionState::kPaused; ++i) {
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
