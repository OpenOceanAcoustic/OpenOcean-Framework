#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string_view>
#include <vector>

#include "openocean/compiler/execution_plan_validator.hpp"
#include "openocean/contracts/field_binding.hpp"

using namespace openocean;
using namespace openocean::compiler;

namespace {

PlanPinContract pin(std::string id, std::string schema, std::string type) {
    PlanPinContract contract;
    contract.pin_id = std::move(id);
    contract.schema_id = std::move(schema);
    contract.type_id = std::move(type);
    contract.contract_version = 1;
    return contract;
}

PlanNode node(std::string node_id, std::string manifest_node_id) {
    PlanNode n;
    n.node_id = std::move(node_id);
    n.manifest_node_id = std::move(manifest_node_id);
    n.plugin_id = "openocean.core.validator";
    n.plugin_version = "1.0.0";
    n.abi_version = "m19";
    n.contract_version = 1;
    return n;
}

ExecutionPlan valid_plan() {
    ExecutionPlan plan;
    plan.id = "plan-core-validator";
    plan.graph_id = "graph-core-validator";
    plan.version = 0;

    auto source = node("source", "Source");
    source.outputs.push_back(pin("out", "example.source.v1", "example.Source"));

    auto sink = node("sink", "Sink");
    sink.inputs.push_back(pin("in", "example.source.v1", "example.Source"));

    PlanEdge edge;
    edge.edge_id = "e_source_sink";
    edge.from_node_id = "source";
    edge.from_pin_id = "out";
    edge.to_node_id = "sink";
    edge.to_pin_id = "in";
    edge.kind = blueprint::EdgeKind::kData;
    edge.schema_id = "example.source.v1";
    edge.contract_version = 1;
    edge.from_type_id = "example.Source";
    edge.to_type_id = "example.Source";
    edge.connection.resolution = PlanConnectionResolution::kDirectBinding;

    plan.nodes = {std::move(source), std::move(sink)};
    plan.edges = {std::move(edge)};
    plan.topological_order = {"source", "sink"};
    return plan;
}

PlanPinContract exec_pin(std::string id) {
    PlanPinContract contract;
    contract.pin_id = std::move(id);
    contract.kind = blueprint::PinKind::kExec;
    return contract;
}

ExecutionPlan valid_hybrid_plan() {
    ExecutionPlan plan;
    plan.id = "plan-hybrid-validator";
    plan.graph_id = "graph-hybrid-validator";
    plan.version = 4;
    plan.execution_model = blueprint::GraphExecutionModel::kHybridToken;
    plan.context_schema_version = 1;

    auto entry = node("entry", "Flow.Entry");
    entry.control.kind = blueprint::ControlNodeKind::kEntry;
    entry.outputs.push_back(exec_pin("out"));
    auto action = node("action", "Test.Action");
    action.inputs.push_back(exec_pin("in"));
    action.outputs.push_back(exec_pin("out"));
    auto done = node("return", "Flow.Return");
    done.control.kind = blueprint::ControlNodeKind::kReturn;
    done.inputs.push_back(exec_pin("in"));

    plan.nodes = {entry, action, done};
    plan.topological_order = {"entry", "action", "return"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        {"entry-action", "entry", "out", "action", "in"},
        {"action-return", "action", "out", "return", "in"},
    };
    return plan;
}

bool has_code(const std::vector<diagnostics::Diagnostic>& diagnostics, std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

}  // namespace

TEST_CASE("ExecutionPlanValidator: accepts a complete Core execution plan",
          "[unit][compiler][core]") {
    const auto diagnostics = validate_execution_plan(valid_plan());

    REQUIRE(diagnostics.empty());
}

TEST_CASE("ExecutionPlanValidator: rejects missing runtime identities",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.id.clear();
    plan.nodes[0].plugin_id.clear();
    plan.nodes[1].manifest_node_id.clear();

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-001"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-014"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-015"));
}

TEST_CASE("ExecutionPlanValidator: rejects bad topology and edge references",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.topological_order = {"sink", "source", "source"};
    plan.edges[0].from_pin_id = "missing";

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-031"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-045"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-047"));
}

TEST_CASE("ExecutionPlanValidator: rejects incomplete pin contracts",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.nodes[0].outputs[0].schema_id.clear();
    plan.nodes[0].outputs[0].type_id.clear();
    plan.nodes[0].inputs.push_back(pin("out", "example.dup.v1", "example.Dup"));

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-021"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-023"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-024"));
}

TEST_CASE("ExecutionPlanValidator: rejects unsafe declarative mapping provenance",
          "[unit][compiler][core][m16][defensive]") {
    auto plan = valid_plan();
    plan.edges[0].connection.resolution = PlanConnectionResolution::kDeclarativeMapping;

    contracts::FieldBinding binding;
    binding.target_field = "value";
    binding.source = contracts::BindingSource::upstream_field("source", "payload.value");
    binding.mapping.operations.push_back(contracts::MappingOperation{
        .kind = contracts::MappingOperationKind::kUnitConvert,
        .argument = "dB",
    });
    plan.edges[0].connection.field_bindings.push_back(std::move(binding));

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-CONTRACT-MAPPING-002"));
}

TEST_CASE("ExecutionPlanValidator: rejects all node and plan identity omissions",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.graph_id.clear();
    plan.nodes[0].node_id.clear();
    plan.nodes[0].contract_version = 0;

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-002"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-012"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-016"));
}

TEST_CASE("ExecutionPlanValidator: rejects duplicate node ids",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.nodes.push_back(plan.nodes[0]);
    plan.topological_order.push_back("source");

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-013"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-031"));
}

TEST_CASE("ExecutionPlanValidator: rejects empty plans and missing topology",
          "[unit][compiler][core][defensive]") {
    ExecutionPlan plan;
    plan.id = "empty-plan";
    plan.graph_id = "graph";

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-010"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-011"));
    REQUIRE_FALSE(execution_plan_is_valid(plan));
}

TEST_CASE("ExecutionPlanValidator: optional identity checks can be relaxed",
          "[unit][compiler][core]") {
    auto plan = valid_plan();
    plan.id.clear();
    plan.graph_id.clear();
    plan.nodes[0].plugin_id.clear();
    plan.nodes[0].manifest_node_id.clear();

    ExecutionPlanValidationOptions options;
    options.require_plan_identity = false;
    options.require_plugin_identity = false;
    options.require_executor_identity = false;

    const auto diagnostics = validate_execution_plan(plan, options);

    REQUIRE_FALSE(has_code(diagnostics, "OO-PLAN-VALIDATION-001"));
    REQUIRE_FALSE(has_code(diagnostics, "OO-PLAN-VALIDATION-002"));
    REQUIRE_FALSE(has_code(diagnostics, "OO-PLAN-VALIDATION-014"));
    REQUIRE_FALSE(has_code(diagnostics, "OO-PLAN-VALIDATION-015"));
    REQUIRE(execution_plan_is_valid(plan, options));
}

TEST_CASE("ExecutionPlanValidator: rejects every pin contract omission",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.nodes[0].outputs[0].pin_id.clear();
    plan.nodes[1].inputs[0].contract_version = 0;

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-020"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-022"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-045"));
}

TEST_CASE("ExecutionPlanValidator: rejects missing topo nodes and target references",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.topological_order = {"source", "ghost"};
    plan.edges[0].to_node_id = "missing-target";

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-030"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-032"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-044"));
}

TEST_CASE("ExecutionPlanValidator: rejects malformed edge identity and target pin",
          "[unit][compiler][core][defensive]") {
    auto plan = valid_plan();
    plan.edges.push_back(plan.edges[0]);
    plan.edges.push_back(plan.edges[0]);
    plan.edges[0].edge_id.clear();
    plan.edges[0].contract_version = 0;
    plan.edges[0].to_pin_id = "missing-target-pin";

    const auto diagnostics = validate_execution_plan(plan);

    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-040"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-041"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-042"));
    REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-046"));
}

TEST_CASE("ExecutionPlanValidator: rejects unresolved and incomplete connection provenance",
          "[unit][compiler][core][defensive]") {
    SECTION("rejected connection is not executable") {
        auto plan = valid_plan();
        plan.edges[0].connection.resolution = PlanConnectionResolution::kRejected;

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-050"));
    }

    SECTION("declarative mapping requires bindings") {
        auto plan = valid_plan();
        plan.edges[0].connection.resolution = PlanConnectionResolution::kDeclarativeMapping;

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-051"));
    }

    SECTION("adapter mapping requires adapter id") {
        auto plan = valid_plan();
        plan.edges[0].connection.resolution = PlanConnectionResolution::kAdapter;
        plan.edges[0].connection.adapter_id.clear();

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-052"));
    }
}

TEST_CASE("ExecutionPlanValidator: rejects incomplete declarative binding sources",
          "[unit][compiler][core][m16][defensive]") {
    auto make_mapping_plan = [] {
        auto plan = valid_plan();
        plan.edges[0].connection.resolution = PlanConnectionResolution::kDeclarativeMapping;
        return plan;
    };

    SECTION("missing target field and unknown source") {
        auto plan = make_mapping_plan();
        contracts::FieldBinding binding;
        plan.edges[0].connection.field_bindings.push_back(std::move(binding));

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-060"));
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-061"));
    }

    SECTION("upstream source needs node id and field path") {
        auto plan = make_mapping_plan();
        contracts::FieldBinding binding;
        binding.target_field = "value";
        binding.source = contracts::BindingSource::upstream_field("", "");
        plan.edges[0].connection.field_bindings.push_back(std::move(binding));

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-062"));
    }

    SECTION("graph and runtime parameters need names") {
        auto plan = make_mapping_plan();
        contracts::FieldBinding graph_param;
        graph_param.target_field = "a";
        graph_param.source.type = contracts::BindingSourceType::kGraphParam;
        contracts::FieldBinding runtime_param;
        runtime_param.target_field = "b";
        runtime_param.source.type = contracts::BindingSourceType::kRuntimeParam;
        plan.edges[0].connection.field_bindings = {graph_param, runtime_param};

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-063"));
    }

    SECTION("adapter output needs field path") {
        auto plan = make_mapping_plan();
        contracts::FieldBinding binding;
        binding.target_field = "value";
        binding.source.type = contracts::BindingSourceType::kAdapterOutput;
        plan.edges[0].connection.field_bindings.push_back(std::move(binding));

        const auto diagnostics = validate_execution_plan(plan);

        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-064"));
    }
}

TEST_CASE("ExecutionPlanValidator: accepts a structured hybrid v4 plan",
          "[unit][compiler][hybrid]") {
    REQUIRE(validate_execution_plan(valid_hybrid_plan()).empty());
}

TEST_CASE("ExecutionPlanValidator: rejects malformed hybrid v4 contracts",
          "[unit][compiler][hybrid][defensive]") {
    SECTION("context schema and entry are mandatory") {
        auto plan = valid_hybrid_plan();
        plan.context_schema_version = 0;
        plan.control_flow.entry_node_id.clear();
        const auto diagnostics = validate_execution_plan(plan);
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-082"));
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-083"));
    }

    SECTION("successors must reference exec pins and existing nodes") {
        auto plan = valid_hybrid_plan();
        plan.control_flow.successors[0].target_node_id = "missing";
        const auto diagnostics = validate_execution_plan(plan);
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-085"));
    }

    SECTION("loops require matching bounded descriptors") {
        auto plan = valid_hybrid_plan();
        auto loop = node("loop", "Flow.While");
        loop.control.kind = blueprint::ControlNodeKind::kWhile;
        loop.inputs = {exec_pin("in"), exec_pin("continue")};
        loop.outputs = {exec_pin("body"), exec_pin("completed")};
        plan.nodes.push_back(loop);
        plan.topological_order.push_back("loop");
        plan.control_flow.successors.insert(plan.control_flow.successors.begin(),
                                            {"entry-loop", "entry", "out", "loop", "in"});
        plan.control_flow.successors.erase(plan.control_flow.successors.begin() + 1);
        plan.control_flow.loops.push_back({"loop",
                                           blueprint::ControlNodeKind::kWhile,
                                           0,
                                           0,
                                           {},
                                           "condition",
                                           "body",
                                           "continue",
                                           "break",
                                           "completed"});
        const auto diagnostics = validate_execution_plan(plan);
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-089"));
    }

    SECTION("pure data nodes cannot be stateful or scheduled") {
        auto plan = valid_hybrid_plan();
        plan.nodes[1].activation_mode = blueprint::NodeActivationMode::kPureData;
        plan.nodes[1].execution.stateful = true;
        plan.nodes[1].execution.deterministic = false;
        plan.nodes[1].execution.mode = simulation::NodeExecutionMode::kEventDriven;
        const auto diagnostics = validate_execution_plan(plan);
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-093"));
    }

    SECTION("Continue must target the enclosing loop continue input") {
        auto plan = valid_hybrid_plan();
        auto loop = node("loop", "Flow.While");
        loop.control.kind = blueprint::ControlNodeKind::kWhile;
        loop.control.max_iterations = 8;
        loop.control.max_elapsed_ms = 1000;
        loop.inputs = {exec_pin("in"), exec_pin("continue"), exec_pin("break")};
        loop.outputs = {exec_pin("body"), exec_pin("completed")};
        auto again = node("continue", "Flow.Continue");
        again.control.kind = blueprint::ControlNodeKind::kContinue;
        again.inputs = {exec_pin("in")};
        again.outputs = {exec_pin("out")};
        auto done = node("done", "Flow.Return");
        done.control.kind = blueprint::ControlNodeKind::kReturn;
        done.inputs = {exec_pin("in")};
        plan.nodes = {plan.nodes[0], loop, again, done};
        plan.topological_order = {"entry", "loop", "continue", "done"};
        plan.control_flow.entry_node_id = "entry";
        plan.control_flow.successors = {
            {"entry-loop", "entry", "out", "loop", "in"},
            {"loop-continue", "loop", "body", "continue", "in"},
            {"continue-wrong", "continue", "out", "loop", "break"},
            {"loop-done", "loop", "completed", "done", "in"},
        };
        plan.control_flow.loops = {{"loop",
                                    blueprint::ControlNodeKind::kWhile,
                                    8,
                                    1000,
                                    {},
                                    "condition",
                                    "body",
                                    "continue",
                                    "break",
                                    "completed"}};
        const auto diagnostics = validate_execution_plan(plan);
        REQUIRE(has_code(diagnostics, "OO-PLAN-VALIDATION-094"));
    }
}
