#include "openocean/compiler/execution_plan_validator.hpp"

#include "openocean/contracts/field_binding.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string_view>
#include <vector>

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

bool has_code(const std::vector<diagnostics::Diagnostic>& diagnostics,
              std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto& diagnostic) {
        return diagnostic.code == code;
    });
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
