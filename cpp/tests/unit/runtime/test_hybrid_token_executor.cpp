#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "openocean/api/runner.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot_comparator.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/hybrid_checkpoint.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"
#include "openocean/runtime/run_context.hpp"

using namespace openocean;
using namespace openocean::blueprint;
using namespace openocean::compiler;
using namespace openocean::runtime;

namespace {

PlanPinContract exec_pin(std::string id) {
    PlanPinContract pin;
    pin.pin_id = std::move(id);
    pin.kind = PinKind::kExec;
    return pin;
}

PlanPinContract data_pin(std::string id, std::string type = "json") {
    PlanPinContract pin;
    pin.pin_id = std::move(id);
    pin.kind = PinKind::kData;
    pin.schema_id = "openocean.test.value.v1";
    pin.type_id = std::move(type);
    return pin;
}

PlanNode flow_node(std::string id, ControlNodeKind kind) {
    PlanNode node;
    node.node_id = std::move(id);
    node.manifest_node_id = "Flow." + std::string(to_string(kind));
    node.plugin_id = "openocean.flow";
    node.control.kind = kind;
    return node;
}

PlanNode action_node(std::string id, std::string manifest) {
    PlanNode node;
    node.node_id = std::move(id);
    node.manifest_node_id = std::move(manifest);
    node.plugin_id = "openocean.test";
    node.inputs.push_back(exec_pin("in"));
    node.outputs.push_back(exec_pin("out"));
    return node;
}

CompiledControlSuccessor successor(std::string edge, std::string source, std::string source_pin,
                                   std::string target, std::string target_pin = "in") {
    return {std::move(edge), std::move(source), std::move(source_pin), std::move(target),
            std::move(target_pin)};
}

CompiledOutcomeRoute outcome_route(std::string source, std::string source_pin,
                                   ExecOutcomeClass outcome_class, OutcomeRouteKind route_kind,
                                   std::string edge = {}, std::string target = {}) {
    CompiledOutcomeRoute route;
    route.source_node_id = std::move(source);
    route.source_pin_id = source_pin;
    route.outcome_id = std::move(source_pin);
    route.outcome_class = outcome_class;
    route.route_kind = route_kind;
    route.successor_edge_id = std::move(edge);
    route.target_node_id = std::move(target);
    route.target_pin_id = route.target_node_id.empty() ? std::string{} : "in";
    return route;
}

ExecutionPlan hybrid_plan() {
    ExecutionPlan plan;
    plan.id = "hybrid.runtime.plan";
    plan.graph_id = "hybrid.runtime.graph";
    plan.version = 4;
    plan.execution_model = GraphExecutionModel::kHybridToken;
    plan.context_schema_version = 1;
    return plan;
}

ExecutionPlan runner_hybrid_plan() {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto action = action_node("action", "Test.Action");
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));
    plan.nodes = {entry, action, done};
    plan.topological_order = {"entry", "action", "return"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-action", "entry", "out", "action"),
        successor("action-return", "action", "out", "return"),
    };
    return plan;
}

CompiledCallable identity_callable(std::string asset_id) {
    CompiledCallable callable;
    callable.asset_id = std::move(asset_id);
    callable.asset_digest = "identity-digest";
    callable.signature.kind = CallableKind::kPureFunction;
    callable.signature.signature_id = "identity";
    callable.signature.parameters = {
        {.id = "value",
         .direction = FunctionParameterDirection::kInput,
         .schema_id = "openocean.test.value.v1",
         .type_id = "json",
         .required = true,
         .default_value = std::nullopt},
        {.id = "result",
         .direction = FunctionParameterDirection::kOutput,
         .schema_id = "openocean.test.value.v1",
         .type_id = "json",
         .required = true,
         .default_value = std::nullopt},
    };
    PlanNode entry;
    entry.node_id = "entry";
    entry.manifest_node_id = "Builtin.Language";
    entry.plugin_id = "openocean.builtin";
    entry.language.kind = LanguageNodeKind::kEntry;
    entry.outputs.push_back(data_pin("value"));
    PlanNode result;
    result.node_id = "return";
    result.manifest_node_id = "Builtin.Language";
    result.plugin_id = "openocean.builtin";
    result.language.kind = LanguageNodeKind::kReturn;
    result.inputs.push_back(data_pin("result"));
    PlanEdge pass;
    pass.edge_id = "identity-pass";
    pass.from_node_id = "entry";
    pass.from_pin_id = "value";
    pass.to_node_id = "return";
    pass.to_pin_id = "result";
    pass.kind = EdgeKind::kData;
    pass.schema_id = "openocean.test.value.v1";
    pass.from_type_id = "json";
    pass.to_type_id = "json";
    pass.connection.resolution = PlanConnectionResolution::kDirectBinding;
    callable.nodes = {entry, result};
    callable.edges = {pass};
    callable.topological_order = {"entry", "return"};
    return callable;
}

}  // namespace

TEST_CASE("HybridTokenExecutor deterministically joins structured parallel branch contexts",
          "[runtime][hybrid][parallel]") {
    auto plan = hybrid_plan();
    plan.version = 6;
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto fork = flow_node("fork", ControlNodeKind::kParallelFork);
    fork.inputs.push_back(exec_pin("in"));
    fork.outputs = {exec_pin("branch_a"), exec_pin("branch_b")};
    auto branch_a = flow_node("a", ControlNodeKind::kSequence);
    branch_a.inputs.push_back(exec_pin("in"));
    branch_a.outputs.push_back(exec_pin("out"));
    auto branch_b = flow_node("b", ControlNodeKind::kSequence);
    branch_b.inputs.push_back(exec_pin("in"));
    branch_b.outputs.push_back(exec_pin("out"));
    auto join = flow_node("join", ControlNodeKind::kParallelJoin);
    join.inputs = {exec_pin("branch_a"), exec_pin("branch_b")};
    join.outputs.push_back(exec_pin("completed"));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));
    plan.nodes = {entry, fork, branch_a, branch_b, join, done};
    plan.topological_order = {"entry", "fork", "a", "b", "join", "return"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-fork", "entry", "out", "fork"),
        successor("fork-a", "fork", "branch_a", "a"),
        successor("fork-b", "fork", "branch_b", "b"),
        successor("a-join", "a", "out", "join", "branch_a"),
        successor("b-join", "b", "out", "join", "branch_b"),
        successor("join-return", "join", "completed", "return"),
    };
    plan.control_flow.parallel_groups.push_back({
        .group_id = "parallel:fork:join", .fork_node_id = "fork", .join_node_id = "join",
        .branch_ids = {"branch_a", "branch_b"},
    });

    std::vector<std::pair<ExecutionEvent::Type, std::string>> baseline;
    for (std::size_t replay = 0; replay < 100U; ++replay) {
        std::vector<std::pair<ExecutionEvent::Type, std::string>> events;
        RunContext context("hybrid-parallel", "workflow");
        context.set_event_sink([&](const ExecutionEvent& event) {
            events.emplace_back(event.type, event.node_id);
        });
        HybridTokenExecutor executor(nullptr, nullptr);
        const auto result = executor.execute(plan, context);
        REQUIRE(result.all_succeeded);
        REQUIRE(result.failed == 0U);
        REQUIRE(result.skipped_by_control == 0U);
        if (replay == 0U)
            baseline = events;
        else
            REQUIRE(events == baseline);
    }

    plan.nodes[2] = action_node("a", "Test.ParallelFailure");
    plan.nodes[3] = action_node("b", "Test.MustBeCancelled");
    std::size_t cancelled_branch_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor(
        "Test.ParallelFailure",
        [](const PlanNode&, RunContext&) { throw std::runtime_error("parallel failure"); }));
    REQUIRE(registry.register_executor("Test.MustBeCancelled",
                                       [&](const PlanNode&, RunContext&) {
                                           ++cancelled_branch_calls;
                                       }));
    RunContext failed_context("hybrid-parallel-failed", "workflow");
    HybridTokenExecutor failed_executor(&registry, nullptr);
    const auto failed = failed_executor.execute(plan, failed_context);
    REQUIRE_FALSE(failed.all_succeeded);
    CHECK(failed.failed == 1U);
    CHECK(cancelled_branch_calls == 0U);
}

TEST_CASE("HybridTokenExecutor lazily evaluates branch data and runs only selected path",
          "[runtime][hybrid][branch]") {
    auto plan = hybrid_plan();

    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));

    PlanNode condition;
    condition.node_id = "condition";
    condition.manifest_node_id = "Test.Condition";
    condition.activation_mode = NodeActivationMode::kPureData;
    condition.outputs.push_back(data_pin("value", "bool"));

    auto branch = flow_node("branch", ControlNodeKind::kIf);
    branch.control.condition_pin_id = "condition";
    branch.inputs = {exec_pin("in"), data_pin("condition", "bool")};
    branch.outputs = {exec_pin("then"), exec_pin("else")};

    auto selected = action_node("selected", "Test.Selected");
    auto rejected = action_node("rejected", "Test.Rejected");
    auto then_return = flow_node("then_return", ControlNodeKind::kReturn);
    then_return.inputs.push_back(exec_pin("in"));
    auto else_return = flow_node("else_return", ControlNodeKind::kReturn);
    else_return.inputs.push_back(exec_pin("in"));

    PlanEdge condition_edge;
    condition_edge.edge_id = "condition-branch";
    condition_edge.from_node_id = "condition";
    condition_edge.from_pin_id = "value";
    condition_edge.to_node_id = "branch";
    condition_edge.to_pin_id = "condition";
    condition_edge.kind = EdgeKind::kData;
    condition_edge.schema_id = "openocean.test.value.v1";
    condition_edge.from_type_id = "bool";
    condition_edge.to_type_id = "bool";
    condition_edge.connection.resolution = PlanConnectionResolution::kDirectBinding;

    plan.nodes = {entry, condition, branch, selected, rejected, then_return, else_return};
    plan.edges.push_back(condition_edge);
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-branch", "entry", "out", "branch"),
        successor("branch-then", "branch", "then", "selected"),
        successor("branch-else", "branch", "else", "rejected"),
        successor("selected-return", "selected", "out", "then_return"),
        successor("rejected-return", "rejected", "out", "else_return"),
    };

    std::vector<std::string> calls;
    NodeExecutorRegistry registry;
    REQUIRE(
        registry.register_executor("Test.Condition", [&](const PlanNode& node, RunContext& ctx) {
            calls.push_back("condition");
            ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "bool",
                         {'t', 'r', 'u', 'e'});
        }));
    REQUIRE(registry.register_executor(
        "Test.Selected", [&](const PlanNode&, RunContext&) { calls.push_back("selected"); }));
    REQUIRE(registry.register_executor(
        "Test.Rejected", [&](const PlanNode&, RunContext&) { calls.push_back("rejected"); }));

    RunContext context("hybrid-branch", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE(result.total_tasks == plan.nodes.size());
    REQUIRE(result.skipped_by_control == 2);
    REQUIRE(calls == std::vector<std::string>{"condition", "selected"});
}

TEST_CASE("Runner seeds fixed Branch input from BlueprintDocument", "[runtime][hybrid][document]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto branch = flow_node("branch", ControlNodeKind::kIf);
    branch.control.condition_pin_id = "condition";
    branch.inputs = {exec_pin("in"), data_pin("condition", "bool")};
    branch.outputs = {exec_pin("then"), exec_pin("else")};
    auto selected = action_node("selected", "Test.Selected");
    auto rejected = action_node("rejected", "Test.Rejected");
    auto then_return = flow_node("then_return", ControlNodeKind::kReturn);
    then_return.inputs.push_back(exec_pin("in"));
    auto else_return = flow_node("else_return", ControlNodeKind::kReturn);
    else_return.inputs.push_back(exec_pin("in"));
    plan.nodes = {entry, branch, selected, rejected, then_return, else_return};
    plan.topological_order = {"entry",    "branch",      "selected",
                              "rejected", "then_return", "else_return"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-branch", "entry", "out", "branch"),
        successor("branch-selected", "branch", "then", "selected"),
        successor("branch-rejected", "branch", "else", "rejected"),
        successor("selected-return", "selected", "out", "then_return"),
        successor("rejected-return", "rejected", "out", "else_return"),
    };

    BlueprintDocument document;
    document.graph.id = plan.graph_id;
    document.node_payloads.emplace("branch", nlohmann::json{{"value", true}});

    std::vector<std::string> calls;
    NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor(
        "Test.Selected", [&](const PlanNode&, RunContext&) { calls.push_back("selected"); }));
    REQUIRE(executors.register_executor(
        "Test.Rejected", [&](const PlanNode&, RunContext&) { calls.push_back("rejected"); }));

    api::RunnerRequest request;
    request.precompiled_plan = plan;
    request.blueprint_document = std::move(document);
    request.run_id = "hybrid-fixed-branch";
    request.workflow_name = "Hybrid fixed Branch";
    request.node_executors = &executors;
    const auto result = api::Runner{}.run(request);

    REQUIRE(result.ok());
    CHECK(calls == std::vector<std::string>{"selected"});
}

TEST_CASE("Hybrid pure data cache ignores activation ids and invalidates configuration changes",
          "[runtime][hybrid][cache]") {
    auto plan = hybrid_plan();
    plan.blueprint_digest = "hybrid-cache-blueprint";
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    PlanNode condition;
    condition.node_id = "condition";
    condition.manifest_node_id = "Test.CachedCondition";
    condition.plugin_id = "openocean.test";
    condition.configuration_digest = "condition-v1";
    condition.activation_mode = NodeActivationMode::kPureData;
    condition.outputs.push_back(data_pin("value", "bool"));
    auto branch = flow_node("branch", ControlNodeKind::kIf);
    branch.control.condition_pin_id = "condition";
    branch.inputs = {exec_pin("in"), data_pin("condition", "bool")};
    branch.outputs = {exec_pin("then"), exec_pin("else")};
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));
    auto else_done = flow_node("else_return", ControlNodeKind::kReturn);
    else_done.inputs.push_back(exec_pin("in"));
    PlanEdge condition_edge;
    condition_edge.edge_id = "condition-branch";
    condition_edge.from_node_id = "condition";
    condition_edge.from_pin_id = "value";
    condition_edge.to_node_id = "branch";
    condition_edge.to_pin_id = "condition";
    condition_edge.kind = EdgeKind::kData;
    condition_edge.schema_id = "openocean.test.value.v1";
    condition_edge.from_type_id = "bool";
    condition_edge.to_type_id = "bool";
    condition_edge.connection.resolution = PlanConnectionResolution::kDirectBinding;
    plan.nodes = {entry, condition, branch, done, else_done};
    for (auto& node : plan.nodes) {
        if (node.configuration_digest.empty()) {
            node.configuration_digest = "config-" + node.node_id;
        }
    }
    plan.topological_order = {"condition", "entry", "branch", "return", "else_return"};
    plan.edges = {condition_edge};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-branch", "entry", "out", "branch"),
        successor("branch-return", "branch", "then", "return"),
        successor("branch-else-return", "branch", "else", "else_return"),
    };

    std::size_t condition_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor(
        "Test.CachedCondition", [&](const PlanNode& node, RunContext& context) {
            ++condition_calls;
            context.put_data(node.node_id, "value", "openocean.test.value.v1", "bool",
                             {'t', 'r', 'u', 'e'});
        }));
    const auto cache_root = std::filesystem::temp_directory_path() / "openocean-hybrid-pure-cache";
    std::error_code ec;
    std::filesystem::remove_all(cache_root, ec);

    api::Runner runner;
    api::RunnerRequest request;
    request.precompiled_plan = plan;
    request.workflow_name = "workflow";
    request.node_executors = &registry;
    request.cache_root = cache_root;
    request.run_id = "hybrid-cache-first";
    const auto first = runner.run(request);
    INFO("stage=" << api::to_string(first.stage) << " status=" << api::to_string(first.status));
    std::string first_diagnostics;
    for (const auto& diagnostic : first.diagnostics) {
        first_diagnostics += diagnostic.code + ": " + diagnostic.message + "\n";
    }
    INFO(first_diagnostics);
    REQUIRE(first.ok());
    CHECK(condition_calls == 1);

    request.run_id = "hybrid-cache-second";
    const auto second = runner.run(request);
    REQUIRE(second.ok());
    CHECK(condition_calls == 1);
    CHECK(second.execution.skipped_by_cache == 1);

    request.run_id = "hybrid-cache-changed";
    request.precompiled_plan->nodes[1].configuration_digest = "condition-v2";
    const auto changed = runner.run(request);
    REQUIRE(changed.ok());
    CHECK(condition_calls == 2);

    std::filesystem::remove_all(cache_root, ec);
}

TEST_CASE("HybridTokenExecutor preserves sequence output order", "[runtime][hybrid][sequence]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto sequence = flow_node("sequence", ControlNodeKind::kSequence);
    sequence.inputs.push_back(exec_pin("in"));
    sequence.outputs = {exec_pin("01"), exec_pin("02")};
    auto first = action_node("first", "Test.First");
    auto second = action_node("second", "Test.Second");
    auto first_return = flow_node("first_return", ControlNodeKind::kReturn);
    auto second_return = flow_node("second_return", ControlNodeKind::kReturn);

    plan.nodes = {entry, sequence, first, second, first_return, second_return};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-sequence", "entry", "out", "sequence"),
        successor("sequence-second", "sequence", "02", "second"),
        successor("sequence-first", "sequence", "01", "first"),
        successor("first-return", "first", "out", "first_return"),
        successor("second-return", "second", "out", "second_return"),
    };

    std::vector<std::string> calls;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor(
        "Test.First", [&](const PlanNode&, RunContext&) { calls.push_back("first"); }));
    REQUIRE(registry.register_executor(
        "Test.Second", [&](const PlanNode&, RunContext&) { calls.push_back("second"); }));

    RunContext context("hybrid-sequence", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE(calls == std::vector<std::string>{"first", "second"});
}

TEST_CASE("HybridTokenExecutor routes a node failure only through an explicit failed outlet",
          "[runtime][hybrid][failure]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto action = action_node("action", "Test.FailingAction");
    action.outputs.push_back(exec_pin("failed"));
    auto recovery = action_node("recovery", "Test.Recovery");
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));
    plan.nodes = {entry, action, recovery, done};
    plan.topological_order = {"entry", "action", "recovery", "return"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-action", "entry", "out", "action"),
        successor("action-recovery", "action", "failed", "recovery"),
        successor("recovery-return", "recovery", "out", "return"),
    };
    plan.control_flow.outcome_routes.push_back(
        outcome_route("action", "failed", ExecOutcomeClass::kFailure,
                      OutcomeRouteKind::kExplicitSuccessor, "action-recovery", "recovery"));

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.FailingAction", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("expected failure");
    }));
    std::size_t recovered = 0;
    REQUIRE(registry.register_executor("Test.Recovery",
                                       [&](const PlanNode&, RunContext&) { ++recovered; }));
    const auto snapshot_path =
        std::filesystem::temp_directory_path() / "openocean-hybrid-recovered-snapshot.json";
    std::error_code ec;
    std::filesystem::remove(snapshot_path, ec);
    RunContext context("hybrid-failed-outlet", "workflow");
    context.set_run_snapshot_path(snapshot_path);
    HybridTokenExecutor executor(&registry, nullptr);

    const auto result = executor.execute(plan, context);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.completed_with_recovery);
    CHECK(result.failed == 0);
    CHECK(result.handled_failures == 1);
    CHECK(recovered == 1);
    CHECK(context.node_provenance_attributes("action").at("control.failure.handled") == "true");
    provenance::ProvenanceWriter writer;
    const auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    CHECK(snapshot.value().metadata.outcome == provenance::RunOutcome::kCompletedWithRecovery);
    const auto failed = std::find_if(snapshot.value().nodes.begin(), snapshot.value().nodes.end(),
                                     [](const auto& record) { return record.node_id == "action"; });
    REQUIRE(failed != snapshot.value().nodes.end());
    CHECK(failed->failed);
    CHECK(failed->failure_handled);
    CHECK(failed->attributes.at("control.outcome.route") == "explicit_successor");
    std::filesystem::remove(snapshot_path, ec);
}

TEST_CASE("HybridTokenExecutor routes an unconnected failure to Graph Failed",
          "[runtime][hybrid][failure][terminal]") {
    auto plan = hybrid_plan();
    plan.version = 5;
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto action = action_node("action", "Test.FailingAction");
    action.outputs.push_back(exec_pin("failed"));
    auto unreachable = action_node("unreachable", "Test.Unreachable");
    plan.nodes = {entry, action, unreachable};
    plan.topological_order = {"entry", "action", "unreachable"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-action", "entry", "out", "action"),
    };
    plan.control_flow.outcome_routes.push_back(outcome_route(
        "action", "failed", ExecOutcomeClass::kFailure, OutcomeRouteKind::kGraphFailed));

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.FailingAction", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("expected failure");
    }));
    std::size_t unreachable_calls = 0;
    REQUIRE(registry.register_executor("Test.Unreachable",
                                       [&](const PlanNode&, RunContext&) { ++unreachable_calls; }));
    RunContext context("hybrid-graph-failed", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);

    const auto result = executor.execute(plan, context);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE_FALSE(result.completed_with_recovery);
    CHECK(result.failed == 1);
    CHECK(result.handled_failures == 0);
    CHECK(unreachable_calls == 0);
    CHECK(context.node_provenance_attributes("action").at("control.failure.route") ==
          "graph_failed");
}

TEST_CASE("Hybrid checkpoint preserves handled failures across resume",
          "[runtime][hybrid][checkpoint][failure]") {
    HybridExecutionCheckpoint checkpoint;
    checkpoint.context_schema_version = 1;
    checkpoint.source_run_id = "source-run";
    checkpoint.plan_id = "plan";
    checkpoint.plan_digest = std::string(64, 'a');
    checkpoint.blueprint_digest = std::string(64, 'b');
    checkpoint.version_lock_digest = std::string(64, 'c');
    checkpoint.next_sequence = 3;
    checkpoint.next_activation_sequence = 4;
    checkpoint.handled_failure_nodes = {"writer", "compute", "writer"};
    checkpoint.parallel_joins = {
        {.group_id = "parallel:z", .parent = ContextAddress::root(),
         .arrived_branch_ids = {"branch_b", "branch_a"}},
        {.group_id = "parallel:a", .parent = ContextAddress::root(),
         .arrived_branch_ids = {"branch_c"}},
    };

    const auto encoded = serialize_hybrid_checkpoint(checkpoint);
    REQUIRE(encoded.ok());
    const auto decoded = parse_hybrid_checkpoint(encoded.value());
    REQUIRE(decoded.ok());
    CHECK(decoded.value().version == kHybridCheckpointVersion);
    CHECK(decoded.value().handled_failure_nodes == std::vector<std::string>{"compute", "writer"});
    REQUIRE(decoded.value().parallel_joins.size() == 2U);
    CHECK(decoded.value().parallel_joins.front().group_id == "parallel:a");
    CHECK(decoded.value().parallel_joins.back().arrived_branch_ids ==
          std::vector<std::string>{"branch_a", "branch_b"});
}

TEST_CASE("Runner executes a typed Blueprint callable from a hybrid action",
          "[runtime][hybrid][language]") {
    auto plan = hybrid_plan();
    plan.language.root_asset_id = "root-workflow";
    plan.language.digest = "language-program-digest";
    plan.language.callables.push_back(identity_callable("identity-function"));

    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    PlanNode source;
    source.node_id = "source";
    source.manifest_node_id = "Test.LanguageSource";
    source.plugin_id = "openocean.test";
    source.activation_mode = NodeActivationMode::kPureData;
    source.outputs.push_back(data_pin("value"));
    auto call = action_node("call", "Builtin.Language");
    call.language.kind = LanguageNodeKind::kCall;
    call.language.target_asset_id = "identity-function";
    call.inputs.push_back(data_pin("value"));
    call.outputs.push_back(data_pin("result"));
    auto collect = action_node("collect", "Test.LanguageCollect");
    collect.inputs.push_back(data_pin("result"));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));

    PlanEdge source_to_call;
    source_to_call.edge_id = "source-call";
    source_to_call.from_node_id = "source";
    source_to_call.from_pin_id = "value";
    source_to_call.to_node_id = "call";
    source_to_call.to_pin_id = "value";
    source_to_call.kind = EdgeKind::kData;
    source_to_call.schema_id = "openocean.test.value.v1";
    source_to_call.from_type_id = "json";
    source_to_call.to_type_id = "json";
    source_to_call.connection.resolution = PlanConnectionResolution::kDirectBinding;
    auto call_to_collect = source_to_call;
    call_to_collect.edge_id = "call-collect";
    call_to_collect.from_node_id = "call";
    call_to_collect.from_pin_id = "result";
    call_to_collect.to_node_id = "collect";
    call_to_collect.to_pin_id = "result";

    plan.nodes = {entry, source, call, collect, done};
    plan.topological_order = {"source", "entry", "call", "collect", "return"};
    plan.edges = {source_to_call, call_to_collect};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-call", "entry", "out", "call"),
        successor("call-collect", "call", "out", "collect"),
        successor("collect-return", "collect", "out", "return"),
    };

    std::string collected;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor(
        "Test.LanguageSource", [](const PlanNode& node, RunContext& context) {
            const std::string payload = "42";
            context.put_data(node.node_id, "value", "openocean.test.value.v1", "json",
                             {payload.begin(), payload.end()});
        }));
    REQUIRE(registry.register_executor(
        "Test.LanguageCollect", [&](const PlanNode& node, RunContext& context) {
            const auto payload =
                context.get_data(node.node_id, "result", "openocean.test.value.v1", "json");
            collected.assign(payload.begin(), payload.end());
        }));

    api::RunnerRequest request;
    request.precompiled_plan = plan;
    request.run_id = "hybrid-language";
    request.workflow_name = "workflow";
    request.node_executors = &registry;
    std::string failure_message;
    request.event_sink = [&](const ExecutionEvent& event) {
        if (event.type == ExecutionEvent::Type::kTaskFailed) {
            failure_message = event.message;
        }
    };
    api::Runner runner;
    const auto result = runner.run(request);

    INFO("stage=" << api::to_string(result.stage) << " status=" << api::to_string(result.status)
                  << " total=" << result.execution.total_tasks << " succeeded="
                  << result.execution.succeeded << " failed=" << result.execution.failed
                  << " skipped=" << result.execution.skipped_by_control
                  << " event=" << failure_message);
    for (const auto& diagnostic : result.diagnostics) {
        INFO(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(result.ok());
    CHECK(collected == "42");
}

TEST_CASE("HybridTokenExecutor never executes an action without an exec token",
          "[runtime][hybrid][defensive]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    auto orphan = action_node("orphan", "Test.Orphan");
    plan.nodes = {entry, done, orphan};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {successor("entry-return", "entry", "out", "return")};

    bool called = false;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.Orphan",
                                       [&](const PlanNode&, RunContext&) { called = true; }));

    RunContext context("hybrid-orphan", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE_FALSE(called);
}

TEST_CASE("HybridTokenExecutor executes ForEach iterations in deterministic order",
          "[runtime][hybrid][loop]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));

    PlanNode items;
    items.node_id = "items";
    items.manifest_node_id = "Test.Items";
    items.activation_mode = NodeActivationMode::kPureData;
    items.outputs.push_back(data_pin("value"));

    auto loop = flow_node("loop", ControlNodeKind::kForEach);
    loop.control.max_iterations = 8;
    loop.control.max_elapsed_ms = 1000;
    loop.control.parameter_pin_id = "items";
    loop.control.body_entry_pin_id = "body";
    loop.inputs = {exec_pin("in"), exec_pin("continue"), exec_pin("break"), data_pin("items")};
    loop.outputs = {exec_pin("body"), exec_pin("completed"), data_pin("item"),
                    data_pin("index", "int64")};

    auto step = action_node("step", "Test.Step");
    step.inputs.push_back(data_pin("item"));
    auto continue_node = flow_node("continue", ControlNodeKind::kContinue);
    continue_node.inputs.push_back(exec_pin("in"));
    continue_node.outputs.push_back(exec_pin("out"));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));

    PlanEdge items_edge;
    items_edge.edge_id = "items-loop";
    items_edge.from_node_id = "items";
    items_edge.from_pin_id = "value";
    items_edge.to_node_id = "loop";
    items_edge.to_pin_id = "items";
    items_edge.kind = EdgeKind::kData;
    items_edge.schema_id = "openocean.test.value.v1";
    items_edge.from_type_id = "json";
    items_edge.to_type_id = "json";
    items_edge.connection.resolution = PlanConnectionResolution::kDirectBinding;

    PlanEdge item_edge = items_edge;
    item_edge.edge_id = "loop-step-item";
    item_edge.from_node_id = "loop";
    item_edge.from_pin_id = "item";
    item_edge.to_node_id = "step";
    item_edge.to_pin_id = "item";

    plan.nodes = {entry, items, loop, step, continue_node, done};
    plan.topological_order = {"items", "entry", "loop", "step", "continue", "return"};
    plan.edges = {items_edge, item_edge};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-loop", "entry", "out", "loop"),
        successor("loop-step", "loop", "body", "step"),
        successor("step-continue", "step", "out", "continue"),
        successor("continue-loop", "continue", "out", "loop", "continue"),
        successor("loop-return", "loop", "completed", "return"),
    };
    plan.control_flow.loops.push_back({"loop",
                                       ControlNodeKind::kForEach,
                                       8,
                                       1000,
                                       "items",
                                       {},
                                       "body",
                                       "continue",
                                       "break",
                                       "completed"});

    std::vector<std::string> values;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.Items", [](const PlanNode& node, RunContext& ctx) {
        const std::string json = "[10,20,30]";
        ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "json",
                     {json.begin(), json.end()});
    }));
    REQUIRE(registry.register_executor("Test.Step", [&](const PlanNode& node, RunContext& ctx) {
        const auto value = ctx.get_data(node.node_id, "item", "openocean.test.value.v1", "json");
        values.emplace_back(value.begin(), value.end());
    }));

    RunContext context("hybrid-foreach", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE(values == std::vector<std::string>{"10", "20", "30"});
}

TEST_CASE("Runner resumes hybrid ForEach without repeating committed iterations",
          "[runtime][hybrid][checkpoint]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));

    PlanNode items;
    items.node_id = "items";
    items.manifest_node_id = "Test.ResumeItems";
    items.plugin_id = "openocean.test";
    items.activation_mode = NodeActivationMode::kPureData;
    items.outputs.push_back(data_pin("value"));

    auto loop = flow_node("loop", ControlNodeKind::kForEach);
    loop.control.max_iterations = 8;
    loop.control.max_elapsed_ms = 1000;
    loop.control.parameter_pin_id = "items";
    loop.control.body_entry_pin_id = "body";
    loop.inputs = {exec_pin("in"), exec_pin("continue"), exec_pin("break"), data_pin("items")};
    loop.outputs = {exec_pin("body"), exec_pin("completed"), data_pin("item"),
                    data_pin("index", "int64")};

    auto step = action_node("step", "Test.ResumeStep");
    step.inputs.push_back(data_pin("item"));
    auto continue_node = flow_node("continue", ControlNodeKind::kContinue);
    continue_node.inputs.push_back(exec_pin("in"));
    continue_node.outputs.push_back(exec_pin("out"));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in"));

    PlanEdge items_edge;
    items_edge.edge_id = "items-loop";
    items_edge.from_node_id = "items";
    items_edge.from_pin_id = "value";
    items_edge.to_node_id = "loop";
    items_edge.to_pin_id = "items";
    items_edge.kind = EdgeKind::kData;
    items_edge.schema_id = "openocean.test.value.v1";
    items_edge.from_type_id = "json";
    items_edge.to_type_id = "json";
    items_edge.connection.resolution = PlanConnectionResolution::kDirectBinding;

    PlanEdge item_edge = items_edge;
    item_edge.edge_id = "loop-step-item";
    item_edge.from_node_id = "loop";
    item_edge.from_pin_id = "item";
    item_edge.to_node_id = "step";
    item_edge.to_pin_id = "item";

    plan.nodes = {entry, items, loop, step, continue_node, done};
    plan.topological_order = {"items", "entry", "loop", "step", "continue", "return"};
    plan.edges = {items_edge, item_edge};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-loop", "entry", "out", "loop"),
        successor("loop-step", "loop", "body", "step"),
        successor("step-continue", "step", "out", "continue"),
        successor("continue-loop", "continue", "out", "loop", "continue"),
        successor("loop-return", "loop", "completed", "return"),
    };
    plan.control_flow.loops.push_back({"loop",
                                       ControlNodeKind::kForEach,
                                       8,
                                       1000,
                                       "items",
                                       {},
                                       "body",
                                       "continue",
                                       "break",
                                       "completed"});

    std::vector<std::string> values;
    bool requested_pause = false;
    NodeExecutorRegistry registry;
    REQUIRE(
        registry.register_executor("Test.ResumeItems", [](const PlanNode& node, RunContext& ctx) {
            const std::string json = "[10,20,30]";
            ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "json",
                         {json.begin(), json.end()});
        }));
    REQUIRE(registry.register_executor("Test.ResumeStep", [&](const PlanNode& node,
                                                              RunContext& ctx) {
        const auto value = ctx.get_data(node.node_id, "item", "openocean.test.value.v1", "json");
        values.emplace_back(value.begin(), value.end());
        if (!requested_pause) {
            requested_pause = true;
            ctx.request_pause("checkpoint after committed iteration");
        }
    }));

    const auto root = std::filesystem::temp_directory_path() / "openocean-hybrid-checkpoint-test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    REQUIRE(std::filesystem::create_directories(root));

    api::RunnerRequest first;
    first.precompiled_plan = plan;
    first.run_id = "hybrid-checkpoint-first";
    first.workflow_name = "workflow";
    first.node_executors = &registry;
    first.snapshot_path = root / "paused.json";

    api::Runner runner;
    const auto paused = runner.run(first);
    std::string pause_diagnostics;
    for (const auto& diagnostic : paused.diagnostics) {
        pause_diagnostics += diagnostic.code + ": " + diagnostic.message + "\n";
    }
    INFO("pause stage=" << api::to_string(paused.stage)
                        << " status=" << api::to_string(paused.status) << "\n"
                        << pause_diagnostics);
    REQUIRE(paused.execution.paused > 0);
    REQUIRE(values == std::vector<std::string>{"10"});

    provenance::ProvenanceWriter writer;
    const auto paused_snapshot = writer.read_json(first.snapshot_path);
    REQUIRE(paused_snapshot.ok());
    REQUIRE(paused_snapshot.value().metadata.outcome == provenance::RunOutcome::kPaused);
    REQUIRE(paused_snapshot.value().attributes.at("checkpoint.resumable") == "true");
    const auto checkpoint_name = paused_snapshot.value().attributes.at("checkpoint.hybrid.path");
    const auto checkpoint_path = root / checkpoint_name;
    REQUIRE(std::filesystem::is_regular_file(checkpoint_path));

    std::ifstream checkpoint_input(checkpoint_path, std::ios::binary);
    REQUIRE(checkpoint_input.good());
    const std::string checkpoint_text{std::istreambuf_iterator<char>(checkpoint_input),
                                      std::istreambuf_iterator<char>()};
    REQUIRE_FALSE(checkpoint_text.empty());

    {
        std::ofstream corrupt(checkpoint_path, std::ios::binary | std::ios::trunc);
        REQUIRE(corrupt.good());
        corrupt << R"({"format":"tampered"})";
    }
    api::RunnerRequest corrupt_request = first;
    corrupt_request.run_id = "hybrid-checkpoint-corrupt";
    corrupt_request.snapshot_path = root / "corrupt-resume.json";
    corrupt_request.resume_snapshot_path = root / "paused.json";
    const auto corrupt_resume = runner.resume(corrupt_request);
    REQUIRE_FALSE(corrupt_resume.ok());
    CHECK(values == std::vector<std::string>{"10"});

    {
        std::ofstream restore(checkpoint_path, std::ios::binary | std::ios::trunc);
        REQUIRE(restore.good());
        restore << checkpoint_text;
    }
    api::RunnerRequest incompatible_request = first;
    incompatible_request.run_id = "hybrid-checkpoint-incompatible";
    incompatible_request.snapshot_path = root / "incompatible-resume.json";
    incompatible_request.resume_snapshot_path = root / "paused.json";
    incompatible_request.precompiled_plan->context_schema_version = 2;
    const auto incompatible_resume = runner.resume(incompatible_request);
    REQUIRE_FALSE(incompatible_resume.ok());
    CHECK(values == std::vector<std::string>{"10"});

    api::RunnerRequest second = first;
    second.run_id = "hybrid-checkpoint-second";
    second.snapshot_path = root / "resumed.json";
    second.resume_snapshot_path = root / "paused.json";
    const auto resumed = runner.resume(second);

    INFO("stage=" << api::to_string(resumed.stage) << " status=" << api::to_string(resumed.status));
    for (const auto& diagnostic : resumed.diagnostics) {
        INFO(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(resumed.ok());
    REQUIRE(values == std::vector<std::string>{"10", "20", "30"});

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("HybridTokenExecutor re-evaluates While condition at every iteration",
          "[runtime][hybrid][while]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));

    PlanNode condition;
    condition.node_id = "condition";
    condition.manifest_node_id = "Test.WhileCondition";
    condition.activation_mode = NodeActivationMode::kPureData;
    condition.outputs.push_back(data_pin("value", "bool"));

    auto loop = flow_node("loop", ControlNodeKind::kWhile);
    loop.control.max_iterations = 4;
    loop.control.max_elapsed_ms = 1000;
    loop.control.condition_pin_id = "condition";
    loop.control.body_entry_pin_id = "body";
    loop.inputs = {exec_pin("in"), exec_pin("continue"), exec_pin("break"),
                   data_pin("condition", "bool")};
    loop.outputs = {exec_pin("body"), exec_pin("completed")};

    auto step = action_node("step", "Test.WhileStep");
    auto continue_node = flow_node("continue", ControlNodeKind::kContinue);
    continue_node.inputs.push_back(exec_pin("in"));
    continue_node.outputs.push_back(exec_pin("out"));
    auto done = flow_node("return", ControlNodeKind::kReturn);

    PlanEdge condition_edge;
    condition_edge.edge_id = "condition-loop";
    condition_edge.from_node_id = "condition";
    condition_edge.from_pin_id = "value";
    condition_edge.to_node_id = "loop";
    condition_edge.to_pin_id = "condition";
    condition_edge.kind = EdgeKind::kData;
    condition_edge.schema_id = "openocean.test.value.v1";
    condition_edge.from_type_id = "bool";
    condition_edge.to_type_id = "bool";
    condition_edge.connection.resolution = PlanConnectionResolution::kDirectBinding;

    plan.nodes = {entry, condition, loop, step, continue_node, done};
    plan.edges = {condition_edge};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-loop", "entry", "out", "loop"),
        successor("loop-step", "loop", "body", "step"),
        successor("step-continue", "step", "out", "continue"),
        successor("continue-loop", "continue", "out", "loop", "continue"),
        successor("loop-return", "loop", "completed", "return"),
    };

    std::size_t condition_calls = 0;
    std::size_t step_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor(
        "Test.WhileCondition", [&](const PlanNode& node, RunContext& ctx) {
            const std::string value = condition_calls++ < 2 ? "true" : "false";
            ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "bool",
                         {value.begin(), value.end()});
        }));
    REQUIRE(registry.register_executor("Test.WhileStep",
                                       [&](const PlanNode&, RunContext&) { ++step_calls; }));

    RunContext context("hybrid-while", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE(condition_calls == 3);
    REQUIRE(step_calls == 2);
}

TEST_CASE("Runner routes ExecutionPlan v4 through HybridTokenExecutor",
          "[runtime][hybrid][runner]") {
    auto plan = runner_hybrid_plan();

    bool called = false;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.Action",
                                       [&](const PlanNode&, RunContext&) { called = true; }));

    api::RunnerRequest request;
    request.precompiled_plan = plan;
    request.run_id = "hybrid-runner";
    request.workflow_name = "workflow";
    request.node_executors = &registry;

    api::Runner runner;
    const auto result = runner.run(request);
    INFO("stage=" << api::to_string(result.stage) << " status=" << api::to_string(result.status));
    std::string diagnostic_text;
    for (const auto& diagnostic : result.diagnostics) {
        diagnostic_text += diagnostic.code + ": " + diagnostic.message + "\n";
    }
    INFO(diagnostic_text);
    REQUIRE(result.ok());
    REQUIRE(called);
}

TEST_CASE("Runner writes an auditable hybrid RunSnapshot", "[runtime][hybrid][snapshot]") {
    auto plan = runner_hybrid_plan();
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.Action", [](const PlanNode&, RunContext&) {}));

    const auto root = std::filesystem::temp_directory_path() / "openocean-hybrid-snapshot-test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    REQUIRE(std::filesystem::create_directories(root));

    api::RunnerRequest request;
    request.precompiled_plan = plan;
    request.run_id = "hybrid-snapshot";
    request.workflow_name = "workflow";
    request.node_executors = &registry;
    request.snapshot_path = root / "snapshot.json";

    api::Runner runner;
    const auto result = runner.run(request);
    std::string snapshot_diagnostics;
    for (const auto& diagnostic : result.diagnostics) {
        snapshot_diagnostics += diagnostic.code + ": " + diagnostic.message + "\n";
    }
    INFO("stage=" << api::to_string(result.stage) << " status=" << api::to_string(result.status));
    INFO(snapshot_diagnostics);
    REQUIRE(result.ok());
    REQUIRE(std::filesystem::is_regular_file(request.snapshot_path));

    provenance::ProvenanceWriter writer;
    const auto snapshot = writer.read_json(request.snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().attributes.at("execution_model") == "hybrid_token");
    REQUIRE(snapshot.value().attributes.at("context_schema_version") == "1");
    const auto entry_record =
        std::find_if(snapshot.value().nodes.begin(), snapshot.value().nodes.end(),
                     [](const auto& record) { return record.node_id == "entry"; });
    REQUIRE(entry_record != snapshot.value().nodes.end());
    REQUIRE(entry_record->attributes.at("control.kind") == "entry");
    REQUIRE(provenance::validate_run_snapshot_consistency(plan, result.execution, snapshot.value())
                .empty());

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("HybridTokenExecutor merges one selected branch through Flow.Phi",
          "[runtime][hybrid][phi]") {
    auto plan = hybrid_plan();
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out"));

    PlanNode condition;
    condition.node_id = "condition";
    condition.manifest_node_id = "Test.PhiCondition";
    condition.plugin_id = "openocean.test";
    condition.activation_mode = NodeActivationMode::kPureData;
    condition.outputs.push_back(data_pin("value", "bool"));

    auto branch = flow_node("branch", ControlNodeKind::kIf);
    branch.control.condition_pin_id = "condition";
    branch.inputs = {exec_pin("in"), data_pin("condition", "bool")};
    branch.outputs = {exec_pin("then"), exec_pin("else")};

    auto selected = action_node("selected", "Test.PhiSelected");
    selected.outputs.push_back(data_pin("value"));
    auto rejected = action_node("rejected", "Test.PhiRejected");
    rejected.outputs.push_back(data_pin("value"));

    auto phi = flow_node("phi", ControlNodeKind::kPhi);
    phi.inputs = {exec_pin("then_exec"), exec_pin("else_exec"), data_pin("then_value"),
                  data_pin("else_value")};
    phi.outputs = {exec_pin("out"), data_pin("value")};
    auto done = flow_node("return", ControlNodeKind::kReturn);

    auto edge = [](std::string id, std::string from_node, std::string from_pin,
                   std::string to_pin) {
        PlanEdge value;
        value.edge_id = std::move(id);
        value.from_node_id = std::move(from_node);
        value.from_pin_id = std::move(from_pin);
        value.to_node_id = "phi";
        value.to_pin_id = std::move(to_pin);
        value.kind = EdgeKind::kData;
        value.schema_id = "openocean.test.value.v1";
        value.from_type_id = "json";
        value.to_type_id = "json";
        value.connection.resolution = PlanConnectionResolution::kDirectBinding;
        return value;
    };

    PlanEdge condition_edge = edge("condition-branch", "condition", "value", "condition");
    condition_edge.to_node_id = "branch";
    condition_edge.from_type_id = "bool";
    condition_edge.to_type_id = "bool";
    plan.edges = {
        condition_edge,
        edge("selected-phi", "selected", "value", "then_value"),
        edge("rejected-phi", "rejected", "value", "else_value"),
    };
    plan.nodes = {entry, condition, branch, selected, rejected, phi, done};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        successor("entry-branch", "entry", "out", "branch"),
        successor("branch-selected", "branch", "then", "selected"),
        successor("branch-rejected", "branch", "else", "rejected"),
        successor("selected-phi", "selected", "out", "phi", "then_exec"),
        successor("rejected-phi", "rejected", "out", "phi", "else_exec"),
        successor("phi-return", "phi", "out", "return"),
    };

    NodeExecutorRegistry registry;
    REQUIRE(
        registry.register_executor("Test.PhiCondition", [](const PlanNode& node, RunContext& ctx) {
            ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "bool",
                         {'t', 'r', 'u', 'e'});
        }));
    REQUIRE(
        registry.register_executor("Test.PhiSelected", [](const PlanNode& node, RunContext& ctx) {
            ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "json", {'4', '2'});
        }));
    REQUIRE(
        registry.register_executor("Test.PhiRejected", [](const PlanNode& node, RunContext& ctx) {
            ctx.put_data(node.node_id, "value", "openocean.test.value.v1", "json", {'-', '1'});
        }));

    RunContext context("hybrid-phi", "workflow");
    HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE(context.has_data("phi", "value", "openocean.test.value.v1", "json"));
    const auto merged = context.get_data("phi", "value", "openocean.test.value.v1", "json");
    REQUIRE(std::string(merged.begin(), merged.end()) == "42");
}
