#include <catch2/catch_test_macros.hpp>

#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/contracts/payload_schema.hpp"

using namespace openocean;
using namespace openocean::blueprint;
using namespace openocean::compiler;

namespace {

Pin pin(std::string id, PinDirection direction) {
    Pin p;
    p.id = std::move(id);
    p.direction = direction;
    p.kind = PinKind::kData;
    p.schema_id = "math.payload";
    p.contract_version = 7;
    p.type_id = "math.payload";
    return p;
}

Node node(std::string id, std::string manifest_node_id) {
    Node n;
    n.id = std::move(id);
    n.manifest_node_id = std::move(manifest_node_id);
    n.plugin_id = "openocean.test.math";
    n.plugin_version = "1.2.3";
    n.abi_version = "m19";
    n.contract_version = 4;
    n.adapter_id = "adapter.math";
    n.adapter_version = "2.0.0";
    return n;
}

contracts::PayloadSchema payload_schema() {
    contracts::FieldSchema field;
    field.id = "value";
    field.type = contracts::PayloadValueType::kInt64;
    field.required = true;

    contracts::PayloadSchema schema;
    schema.schema_id = "math.payload";
    schema.schema_version = "1.0.0";
    schema.fields.push_back(std::move(field));
    return schema;
}

}  // namespace

TEST_CASE("M19 GraphCompiler: propagates blueprint version facts into ExecutionPlan",
          "[unit][compiler][m19]") {
    Graph graph;
    graph.id = "versioned_graph";

    auto producer = node("producer", "Producer");
    producer.outputs.push_back(pin("out", PinDirection::kOutput));
    auto consumer = node("consumer", "Consumer");
    consumer.inputs.push_back(pin("in", PinDirection::kInput));

    REQUIRE(graph.add_node(std::move(producer)));
    REQUIRE(graph.add_node(std::move(consumer)));
    Edge edge;
    edge.id = "e";
    edge.from_node_id = "producer";
    edge.from_pin_id = "out";
    edge.to_node_id = "consumer";
    edge.to_pin_id = "in";
    REQUIRE(graph.add_edge(std::move(edge)));

    CompileOptions options;
    options.require_registered_pin_types = false;
    options.enforce_payload_contracts = true;
    options.payload_schemas.push_back(payload_schema());

    auto result = GraphCompiler{}.compile(graph, options);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->nodes.size() == 2);
    REQUIRE(result.plan->nodes[0].plugin_version == "1.2.3");
    REQUIRE(result.plan->nodes[0].abi_version == "m19");
    REQUIRE(result.plan->nodes[0].adapter_version == "2.0.0");
    REQUIRE(result.plan->edges[0].connection.upstream_schema_version == "1.0.0");
    REQUIRE(result.plan->edges[0].connection.downstream_schema_version == "1.0.0");

    auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
    REQUIRE(round_trip.nodes[0].plugin_version == "1.2.3");
    REQUIRE(round_trip.edges[0].connection.upstream_schema_version == "1.0.0");
}
