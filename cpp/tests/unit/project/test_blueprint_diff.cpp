#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <string_view>

#include "openocean/project/blueprint_diff.hpp"

using namespace openocean;

namespace {

blueprint::BlueprintDocument make_document() {
    blueprint::Graph graph;
    graph.id = "diff.graph";
    blueprint::Node node;
    node.id = "node.a";
    node.manifest_node_id = "Builtin.Value.Json";
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "1.0.0";
    node.outputs.push_back(blueprint::Pin{
        .id = "value",
        .display_name = "Value",
        .direction = blueprint::PinDirection::kOutput,
        .kind = blueprint::PinKind::kData,
        .schema_id = "openocean.test.json",
        .contract_version = 1,
        .type_id = "core.json",
        .adapter_id = {},
        .dataset_mapping_id = {},
        .exec = {},
    });
    REQUIRE(graph.add_node(std::move(node)));
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
    document.node_payloads["node.a"] = nlohmann::json{{"a", 1}, {"b", 2}};
    REQUIRE(document.refresh_content_digest().ok());
    return document;
}

}  // namespace

TEST_CASE("BlueprintDiff ignores object key order and reports semantic payload changes",
          "[unit][project][diff]") {
    auto before = make_document();
    auto same = make_document();
    same.node_payloads["node.a"] = nlohmann::json{{"b", 2}, {"a", 1}};
    REQUIRE(same.refresh_content_digest().ok());

    auto no_change = project::diff_blueprints(before, same);
    REQUIRE(no_change.ok());
    REQUIRE(no_change.value().entries.empty());

    same.node_payloads["node.a"]["b"] = 9;
    REQUIRE(same.refresh_content_digest().ok());
    auto changed = project::diff_blueprints(before, same);
    REQUIRE(changed.ok());
    REQUIRE(changed.value().entries.size() == 1);
    REQUIRE(changed.value().entries.front().object_kind == "payload");
    REQUIRE(changed.value().entries.front().object_id == "node.a");
    REQUIRE(changed.value().entries.front().field_path == "node_payloads.node.a.b");
    REQUIRE(changed.value().entries.front().kind == project::BlueprintDiffKind::kModified);
    REQUIRE(changed.value().entries.front().before_digest !=
            changed.value().entries.front().after_digest);
}

TEST_CASE("BlueprintDiff reports stable node and edge ordering", "[unit][project][diff]") {
    auto before = make_document();
    auto after = make_document();

    blueprint::Node second;
    second.id = "node.b";
    second.manifest_node_id = "Builtin.Sink.SaveJson";
    second.plugin_id = "openocean.builtin";
    second.plugin_version = "1.0.0";
    second.inputs.push_back(blueprint::Pin{
        .id = "input",
        .display_name = "Input",
        .direction = blueprint::PinDirection::kInput,
        .kind = blueprint::PinKind::kData,
        .schema_id = "openocean.test.json",
        .contract_version = 1,
        .type_id = "core.json",
        .adapter_id = {},
        .dataset_mapping_id = {},
        .exec = {},
    });
    REQUIRE(after.graph.add_node(std::move(second)));

    blueprint::Edge edge;
    edge.id = "edge.z";
    edge.from_node_id = "node.a";
    edge.from_pin_id = "value";
    edge.to_node_id = "node.b";
    edge.to_pin_id = "input";
    REQUIRE(after.graph.add_edge(std::move(edge)));
    REQUIRE(after.refresh_content_digest().ok());

    auto diff = project::diff_blueprints(before, after);
    REQUIRE(diff.ok());
    REQUIRE(diff.value().entries.size() == 2);
    REQUIRE(diff.value().entries[0].object_kind == "edge");
    REQUIRE(diff.value().entries[0].object_id == "edge.z");
    REQUIRE(diff.value().entries[0].kind == project::BlueprintDiffKind::kAdded);
    REQUIRE(diff.value().entries[1].object_kind == "node");
    REQUIRE(diff.value().entries[1].object_id == "node.b");
}

TEST_CASE("BlueprintDiff includes asset metadata dependencies and paths",
          "[unit][project][diff][asset]") {
    project::BlueprintAsset before;
    before.asset_id = project::AssetId::parse("11111111-1111-4111-8111-111111111111").value();
    before.display_name = "Before";
    before.document = make_document();
    auto after = before;
    after.display_name = "After";
    after.dependencies.push_back(project::AssetReference{
        .asset_id = project::AssetId::parse("22222222-2222-4222-8222-222222222222").value(),
        .expected_type = "blueprint",
        .pinned_digest = "xxh256:fixture",
    });

    const auto diff = project::diff_blueprint_assets(before, "Assets/Blueprints/before.oobp.json",
                                                     after, "Assets/Blueprints/after.oobp.json");
    REQUIRE(diff.ok());
    const auto has_field = [&](std::string_view field) {
        return std::any_of(diff.value().entries.begin(), diff.value().entries.end(),
                           [&](const auto& entry) { return entry.field_path == field; });
    };
    REQUIRE(has_field("asset.display_name"));
    REQUIRE(has_field("asset.relative_path"));
    REQUIRE(has_field("asset.dependencies"));
}
