#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "openocean/blueprint/patch.hpp"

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

    auto repeated = blueprint::apply_patch(applied.value().document, blueprint::GraphPatch{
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

TEST_CASE("Blueprint patch updates node editor metadata atomically",
          "[unit][blueprint][patch][studio]") {
    const auto original = fixture();
    const auto original_execution = original.compute_execution_digest().value();

    blueprint::GraphPatchOperation metadata;
    metadata.kind = blueprint::GraphPatchKind::kSetNodeMetadata;
    metadata.node_id = "node";
    metadata.node_metadata.position_x = 120.5;
    metadata.node_metadata.position_y = 48.25;
    metadata.node_metadata.comment = "moved in Studio";
    metadata.node_metadata.ui["collapsed"] = "false";

    auto applied = blueprint::apply_patch(
        original, blueprint::GraphPatch{.expected_revision = 0, .operations = {metadata}});
    REQUIRE(applied.ok());
    REQUIRE(applied.value().document.revision == 1);
    const auto* node = applied.value().document.graph.find_node("node");
    REQUIRE(node != nullptr);
    REQUIRE(node->metadata.position_x == 120.5);
    REQUIRE(node->metadata.comment == "moved in Studio");
    REQUIRE(applied.value().document.content_digest != original.content_digest);
    REQUIRE(applied.value().document.compute_execution_digest().value() == original_execution);

    metadata.node_id = "missing";
    auto rejected = blueprint::apply_patch(
        original, blueprint::GraphPatch{.expected_revision = 0, .operations = {metadata}});
    REQUIRE(rejected.is_error());
    REQUIRE(original.revision == 0);
}

TEST_CASE(
    "Blueprint structural patch preserves node and pin diagnostics and permits missing values",
    "[unit][blueprint][patch][defensive]") {
    auto document = fixture();
    blueprint::GraphPatchOperation update;
    update.kind = blueprint::GraphPatchKind::kUpdateNode;
    update.node = document.graph.nodes.front();
    blueprint::Pin required;
    required.id = "value";
    required.direction = blueprint::PinDirection::kInput;
    required.kind = blueprint::PinKind::kData;
    required.schema_id = "number";
    required.type_id = "number";
    update.node.inputs.push_back(required);
    auto draft = blueprint::apply_patch(document, {.expected_revision = 0, .operations = {update}});
    REQUIRE(draft.ok());
    CHECK(draft.value().document.node_payloads.empty());
    update.node.inputs.front().direction = blueprint::PinDirection::kOutput;
    auto invalid = blueprint::apply_patch(draft.value().document,
                                          {.expected_revision = 1, .operations = {update}});
    REQUIRE_FALSE(invalid.ok());
    CHECK(invalid.status().node_id() == "node");
    CHECK(invalid.status().pin_id() == "value");
    CHECK(draft.value().document.graph.nodes.front().inputs.front().direction ==
          blueprint::PinDirection::kInput);
}

TEST_CASE("Blueprint patch preserves typed values and rejects dual representation atomically",
          "[unit][blueprint][patch][structured]") {
    const auto original = fixture();
    blueprint::GraphPatchOperation operation;
    operation.kind = blueprint::GraphPatchKind::kSetNodePayloadJson;
    operation.node_id = "node";
    operation.payload =
        nlohmann::json{{"literal.dot", "true"}, {"items", nlohmann::json::array({1, 2})}};
    auto accepted =
        blueprint::apply_patch(original, {.expected_revision = 0, .operations = {operation}});
    REQUIRE(accepted.ok());
    REQUIRE(accepted.value().document.node_payloads.at("node").at("literal.dot") == "true");
    (*operation.payload)["literal.dot"] = "changed";
    REQUIRE(accepted.value().document.node_payloads.at("node").at("literal.dot") == "true");
    operation.payload_json = "{}";
    REQUIRE(blueprint::apply_patch(original, {.expected_revision = 0, .operations = {operation}})
                .is_error());
    REQUIRE(original.node_payloads.empty());
    REQUIRE(original.revision == 0);
}
