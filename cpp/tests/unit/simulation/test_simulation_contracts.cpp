#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <nlohmann/json.hpp>

#include "openocean/blueprint/document.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/compiler/execution_plan_validator.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/identity/execution_identity.hpp"
#include "openocean/simulation/contracts.hpp"

using namespace openocean;

namespace {

blueprint::Pin event_pin(std::string id, blueprint::PinDirection direction) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.direction = direction;
    pin.kind = blueprint::PinKind::kEvent;
    return pin;
}

blueprint::Node event_node(std::string id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = "test.event";
    node.plugin_id = "openocean.test";
    node.plugin_version = "1.0.0";
    node.abi_version = "pbe4";
    node.inputs.push_back(event_pin("event_in", blueprint::PinDirection::kInput));
    node.outputs.push_back(event_pin("event_out", blueprint::PinDirection::kOutput));
    node.execution.mode = simulation::NodeExecutionMode::kEventDriven;
    node.execution.time_domain_id = "events";
    return node;
}

blueprint::Edge event_edge(std::string id, std::string from, std::string to) {
    blueprint::Edge edge;
    edge.id = std::move(id);
    edge.from_node_id = std::move(from);
    edge.from_pin_id = "event_out";
    edge.to_node_id = std::move(to);
    edge.to_pin_id = "event_in";
    edge.kind = blueprint::EdgeKind::kEvent;
    return edge;
}

}  // namespace

TEST_CASE("SimTime rejects negative values and checked arithmetic overflow",
          "[unit][simulation][time][defensive]") {
    REQUIRE(simulation::SimTime::from_nanoseconds(0).ok());
    REQUIRE(simulation::SimTime::from_nanoseconds(-1).is_error());
    const auto near_max =
        simulation::SimTime::from_nanoseconds(std::numeric_limits<std::int64_t>::max() - 1).value();
    REQUIRE(near_max.checked_add(1).ok());
    REQUIRE(near_max.checked_add(2).is_error());
}

TEST_CASE("Simulation contracts reject unknown wire enum values",
          "[unit][simulation][contract][defensive]") {
    const auto domain =
        nlohmann::json{
            {"id", "bad"},
            {"mode", "future_mode"},
            {"step_ns", 0},
        }
            .get<simulation::TimeDomainSpec>();
    REQUIRE_FALSE(domain.validate().ok());
    const auto execution =
        nlohmann::json{
            {"mode", "future_mode"},
            {"cache_policy", "future_cache"},
        }
            .get<simulation::NodeExecutionSpec>();
    REQUIRE_FALSE(execution.validate().ok());
}

TEST_CASE("BlueprintDocument v1 imports as v2 batch-compatible document",
          "[unit][simulation][blueprint][migration]") {
    blueprint::Graph graph;
    graph.id = "legacy.batch";
    blueprint::Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    REQUIRE(graph.add_node(std::move(node)));

    nlohmann::json legacy{
        {"format", "openocean.blueprint_document"},
        {"format_version", 1},
        {"revision", 7},
        {"graph", graph},
        {"node_payloads", nlohmann::json::object()},
        {"parameters", nlohmann::json::object()},
    };
    cache::FingerprintBuilder fingerprint;
    REQUIRE(fingerprint
                .feed_json("blueprint_document",
                           nlohmann::json{
                               {"format", "openocean.blueprint_document"},
                               {"format_version", 1},
                               {"graph", graph},
                               {"node_payloads", nlohmann::json::object()},
                               {"parameters", nlohmann::json::object()},
                           })
                .ok());
    legacy["content_digest"] = "xxh256:" + fingerprint.finalize_checked().value().to_hex();

    auto migrated = blueprint::BlueprintDocument::from_json(legacy.dump());
    REQUIRE(migrated.ok());
    REQUIRE(migrated.value().format_version == 2);
    REQUIRE_FALSE(migrated.value().simulation.enabled);
    REQUIRE(migrated.value().revision == 7);
    REQUIRE(blueprint::BlueprintDocument::from_json(migrated.value().to_json())
                .value()
                .format_version == 2);
}

TEST_CASE("Compiler emits plan v2 for event cycles and rejects unbounded fixed-step domains",
          "[unit][simulation][compiler]") {
    blueprint::Graph graph;
    graph.id = "event.cycle";
    REQUIRE(graph.add_node(event_node("a")));
    REQUIRE(graph.add_node(event_node("b")));
    REQUIRE(graph.add_edge(event_edge("a_to_b", "a", "b")));
    REQUIRE(graph.add_edge(event_edge("b_to_a", "b", "a")));

    auto document = blueprint::BlueprintDocument::from_graph(graph).value();
    document.simulation.enabled = true;
    document.simulation.time_domains.push_back(simulation::TimeDomainSpec{
        .id = "events",
        .mode = simulation::TimeDomainMode::kDiscreteEvent,
    });
    REQUIRE(document.refresh_content_digest().ok());
    compiler::GraphCompiler compiler;
    auto compiled = compiler.compile(document);
    REQUIRE(compiled.ok());
    REQUIRE(compiled.plan->version == 2);
    REQUIRE(compiled.plan->simulation.enabled);
    REQUIRE(compiled.plan->edges[0].kind == blueprint::EdgeKind::kEvent);
    const auto first_fingerprint = cache::fingerprint_execution_plan(*compiled.plan).value();
    auto changed_plan = *compiled.plan;
    changed_plan.simulation.time_domains[0].priority = 7;
    const auto changed_fingerprint = cache::fingerprint_execution_plan(changed_plan).value();
    REQUIRE(first_fingerprint != changed_fingerprint);
    auto malformed_plan = *compiled.plan;
    malformed_plan.nodes[0].execution.time_domain_id = "missing";
    REQUIRE_FALSE(compiler::validate_execution_plan(malformed_plan).empty());

    document.graph.nodes[0].execution.mode = simulation::NodeExecutionMode::kFixedStep;
    document.graph.nodes[0].execution.time_domain_id = "clock";
    document.simulation.time_domains.push_back(simulation::TimeDomainSpec{
        .id = "clock",
        .mode = simulation::TimeDomainMode::kFixedStep,
        .step_ns = 1'000'000,
    });
    REQUIRE(document.refresh_content_digest().ok());
    auto rejected = compiler.compile(document);
    REQUIRE_FALSE(rejected.ok());
}

TEST_CASE("compiler rejects scheduled output feeding a batch-only node",
          "[unit][simulation][compiler][defensive]") {
    blueprint::Graph graph;
    graph.id = "invalid.dynamic-to-batch";
    REQUIRE(graph.add_node(event_node("scheduled")));
    blueprint::Node batch;
    batch.id = "batch";
    batch.manifest_node_id = "test.batch";
    batch.plugin_id = "openocean.test";
    batch.plugin_version = "1.0.0";
    batch.abi_version = "pbe4";
    batch.inputs.push_back(event_pin("event_in", blueprint::PinDirection::kInput));
    batch.outputs.push_back(event_pin("event_out", blueprint::PinDirection::kOutput));
    REQUIRE(graph.add_node(std::move(batch)));
    REQUIRE(graph.add_edge(event_edge("invalid", "scheduled", "batch")));
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
    document.simulation.enabled = true;
    document.simulation.time_domains.push_back(simulation::TimeDomainSpec{
        .id = "events", .mode = simulation::TimeDomainMode::kDiscreteEvent});
    REQUIRE(document.refresh_content_digest().ok());
    compiler::GraphCompiler compiler;
    const auto result = compiler.compile(document);
    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-COMPILER-SIMULATION-007"; }));
}
