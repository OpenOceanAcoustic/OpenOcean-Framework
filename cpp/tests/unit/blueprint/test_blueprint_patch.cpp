#include "openocean/blueprint/patch.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

using namespace openocean;

namespace {

blueprint::BlueprintDocument fixture() {
    blueprint::Graph graph;
    graph.id = "patch.graph";
    blueprint::Node node;
    node.id = "node";
    node.manifest_node_id = "Builtin.Value.Number";
    REQUIRE(graph.add_node(std::move(node)));
    return blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
}

}  // namespace

TEST_CASE("Blueprint patch applies atomically and increments semantic revision",
          "[unit][blueprint][patch]") {
    const auto original = fixture();
    blueprint::GraphPatch patch;
    patch.expected_revision = 0;
    blueprint::GraphPatchOperation payload;
    payload.kind = blueprint::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "node";
    payload.payload_json = R"({"value":9})";
    patch.operations.push_back(payload);

    auto applied = blueprint::apply_patch(original, patch);
    REQUIRE(applied.ok());
    REQUIRE(applied.value().changed);
    REQUIRE(applied.value().document.revision == 1);
    REQUIRE(applied.value().document.node_payloads.at("node").at("value") == 9);
    REQUIRE(original.node_payloads.empty());

    auto repeated = blueprint::apply_patch(applied.value().document,
                                           blueprint::GraphPatch{
                                               .expected_revision = 1,
                                               .operations = {payload},
                                           });
    REQUIRE(repeated.ok());
    REQUIRE_FALSE(repeated.value().changed);
    REQUIRE(repeated.value().document.revision == 1);
}

TEST_CASE("Blueprint patch rejects stale or partially invalid transactions",
          "[unit][blueprint][patch][defensive]") {
    const auto original = fixture();
    blueprint::GraphPatch stale;
    stale.expected_revision = 7;
    REQUIRE(blueprint::apply_patch(original, stale).is_error());

    blueprint::Node added;
    added.id = "new.node";
    blueprint::GraphPatch transaction;
    transaction.expected_revision = 0;
    blueprint::GraphPatchOperation add;
    add.kind = blueprint::GraphPatchKind::kAddNode;
    add.node = added;
    transaction.operations.push_back(std::move(add));
    blueprint::GraphPatchOperation invalid_payload;
    invalid_payload.kind = blueprint::GraphPatchKind::kSetNodePayloadJson;
    invalid_payload.node_id = "missing";
    invalid_payload.payload_json = R"({"value":1})";
    transaction.operations.push_back(std::move(invalid_payload));

    auto rejected = blueprint::apply_patch(original, transaction);
    REQUIRE(rejected.is_error());
    REQUIRE(original.graph.find_node("new.node") == nullptr);
    REQUIRE(original.revision == 0);
}
