#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "openocean/blueprint/document.hpp"

using namespace openocean;
using namespace openocean::blueprint;

namespace {

Graph one_node_graph() {
    Graph graph;
    graph.id = "document.graph";
    Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "1.0.0";
    node.outputs.push_back(Pin{
        .id = "value",
        .display_name = "Value",
        .direction = PinDirection::kOutput,
        .kind = PinKind::kData,
        .schema_id = "openocean.builtin.value.number",
        .contract_version = 1,
        .type_id = "core.number",
        .adapter_id = {},
        .dataset_mapping_id = {},
        .exec = {},
    });
    REQUIRE(graph.add_node(std::move(node)));
    return graph;
}

}  // namespace

TEST_CASE("BlueprintDocument: round-trip preserves authoring state and semantic digest",
          "[unit][blueprint][document]") {
    auto created = BlueprintDocument::from_graph(one_node_graph());
    REQUIRE(created.ok());
    auto document = std::move(created).value();
    document.revision = 3;
    document.node_payloads["value"] = nlohmann::json{{"value", 2.0}, {"label", "two"}};
    document.parameters["scenario"] = "smoke";
    REQUIRE(document.refresh_content_digest().ok());

    auto parsed = BlueprintDocument::from_json(document.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().format == "openocean.blueprint_document");
    REQUIRE(parsed.value().format_version == 2);
    REQUIRE(parsed.value().revision == 3);
    REQUIRE(parsed.value().graph == document.graph);
    REQUIRE(parsed.value().node_payloads == document.node_payloads);
    REQUIRE(parsed.value().parameters == document.parameters);
    REQUIRE(parsed.value().content_digest == document.content_digest);
}

TEST_CASE("BlueprintDocument: canonical digest ignores JSON object insertion order",
          "[unit][blueprint][document][cache]") {
    auto left = BlueprintDocument::from_graph(one_node_graph()).value();
    auto right = BlueprintDocument::from_graph(one_node_graph()).value();
    left.node_payloads["value"] = nlohmann::json{{"a", 1}, {"b", 2}};
    right.node_payloads["value"] = nlohmann::json{{"b", 2}, {"a", 1}};
    REQUIRE(left.refresh_content_digest().ok());
    REQUIRE(right.refresh_content_digest().ok());

    REQUIRE(left.content_digest == right.content_digest);
    right.node_payloads["value"]["b"] = 9;
    REQUIRE(right.refresh_content_digest().ok());
    REQUIRE(left.content_digest != right.content_digest);
}

TEST_CASE("BlueprintDocument: execution digest excludes editor presentation only",
          "[unit][blueprint][document][studio][cache]") {
    auto original = BlueprintDocument::from_graph(one_node_graph()).value();
    original.node_payloads["value"] = nlohmann::json{{"value", 2.0}};
    REQUIRE(original.refresh_content_digest().ok());
    auto original_execution = original.compute_execution_digest();
    REQUIRE(original_execution.ok());

    auto layout = original;
    auto* node = layout.graph.find_node("value");
    REQUIRE(node != nullptr);
    node->display_name = "Pretty value";
    node->metadata.position_x = 420.0;
    node->metadata.position_y = 180.0;
    node->metadata.comment = "editor-only comment";
    node->metadata.ui["collapsed"] = "true";
    layout.graph.metadata.name = "Authoring title";
    layout.graph.metadata.description = "Editor description";
    layout.graph.metadata.ui["zoom"] = "1.25";
    REQUIRE(layout.refresh_content_digest().ok());
    auto layout_execution = layout.compute_execution_digest();
    REQUIRE(layout_execution.ok());

    REQUIRE(layout.content_digest != original.content_digest);
    REQUIRE(layout_execution.value() == original_execution.value());
    REQUIRE(layout.node_configuration_digest("value").value() ==
            original.node_configuration_digest("value").value());

    layout.node_payloads["value"]["value"] = 9.0;
    REQUIRE(layout.refresh_content_digest().ok());
    REQUIRE(layout.compute_execution_digest().value() != original_execution.value());
    REQUIRE(layout.node_configuration_digest("value").value() !=
            original.node_configuration_digest("value").value());
}

TEST_CASE("BlueprintDocument: legacy Graph JSON migrates without hidden payloads",
          "[unit][blueprint][document][compatibility]") {
    auto parsed = BlueprintDocument::from_json(one_node_graph().to_json());

    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().graph.id == "document.graph");
    REQUIRE(parsed.value().node_payloads.empty());
    REQUIRE(parsed.value().parameters.empty());
    REQUIRE(parsed.value().revision == 0);
    REQUIRE_FALSE(parsed.value().content_digest.empty());
}

TEST_CASE("BlueprintDocument: rejects orphan payload and digest mismatch",
          "[unit][blueprint][document][defensive]") {
    SECTION("orphan payload") {
        auto document = BlueprintDocument::from_graph(one_node_graph()).value();
        document.node_payloads["missing"] = nlohmann::json{{"value", 1}};
        REQUIRE(document.refresh_content_digest().ok());

        auto parsed = BlueprintDocument::from_json(document.to_json());
        REQUIRE(parsed.is_error());
        REQUIRE(parsed.status().field_path().find("node_payloads.missing") != std::string::npos);
    }

    SECTION("digest mismatch") {
        auto document = BlueprintDocument::from_graph(one_node_graph()).value();
        auto encoded = nlohmann::json::parse(document.to_json());
        encoded["content_digest"] = "sha256:not-the-document";

        auto parsed = BlueprintDocument::from_json(encoded.dump());
        REQUIRE(parsed.is_error());
        REQUIRE(parsed.status().field_path() == "content_digest");
    }
}

TEST_CASE("BlueprintDocument: value codecs preserve literal payload data and ownership",
          "[unit][blueprint][document][structured]") {
    auto document = BlueprintDocument::from_graph(one_node_graph()).value();
    document.node_payloads["value"] = {{"a.b", "true"},
                                       {"items", nlohmann::json::array({"{broken", 7})}};
    REQUIRE(document.refresh_content_digest().ok());
    auto wire = document.to_json_value();
    auto decoded = BlueprintDocument::from_json_value(wire);
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().node_payloads.at("value").at("a.b") == "true");
    wire["node_payloads"]["value"]["a.b"] = "changed";
    REQUIRE(decoded.value().node_payloads.at("value").at("a.b") == "true");
    REQUIRE(BlueprintDocument::from_json_value(nlohmann::json("{}")).is_error());
    REQUIRE(BlueprintDocument::from_json("{\"format\":\"x\",\"format\":\"y\"}").is_error());
    REQUIRE(Graph::from_json_value(nlohmann::json::array()).is_error());
}
