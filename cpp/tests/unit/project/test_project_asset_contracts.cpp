#include "openocean/project/asset_id.hpp"
#include "openocean/project/models.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <string>

using namespace openocean;
using namespace openocean::project;

namespace {

blueprint::BlueprintDocument document_fixture() {
    blueprint::Graph graph;
    graph.id = "project.asset.graph";
    return blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
}

}  // namespace

TEST_CASE("AssetId generates RFC 4122 UUID v4 values and accepts injected generators",
          "[unit][project][asset_id]") {
    auto generated = AssetId::generate();
    REQUIRE(generated.ok());
    REQUIRE(generated.value().value().size() == 36);
    REQUIRE(generated.value().value()[14] == '4');
    REQUIRE((generated.value().value()[19] == '8' ||
             generated.value().value()[19] == '9' ||
             generated.value().value()[19] == 'a' ||
             generated.value().value()[19] == 'b'));

    auto injected = AssetId::generate([] {
        return Result<std::string>::Ok("123e4567-e89b-42d3-a456-426614174000");
    });
    REQUIRE(injected.ok());
    REQUIRE(injected.value().value() == "123e4567-e89b-42d3-a456-426614174000");

    REQUIRE(AssetId::parse("123E4567-E89B-42D3-A456-426614174000").is_error());
    REQUIRE(AssetId::parse("123e4567-e89b-12d3-a456-426614174000").is_error());
    REQUIRE(AssetId::parse("../asset").is_error());
}

TEST_CASE("Project asset contracts round-trip without converting AssetId to paths",
          "[unit][project][contracts]") {
    const auto project_id = AssetId::parse("11111111-1111-4111-8111-111111111111").value();
    const auto asset_id = AssetId::parse("22222222-2222-4222-8222-222222222222").value();
    const auto dependency_id = AssetId::parse("33333333-3333-4333-8333-333333333333").value();

    BlueprintProjectManifest manifest;
    manifest.project_id = project_id;
    manifest.name = "PBE03 Project";
    manifest.settings["autosave_seconds"] = 30;
    REQUIRE(manifest.validate().ok());
    auto parsed_manifest = BlueprintProjectManifest::from_json(manifest.to_json());
    REQUIRE(parsed_manifest.ok());
    REQUIRE(parsed_manifest.value().project_id == project_id);
    REQUIRE(parsed_manifest.value().asset_root == "Assets/Blueprints");
    REQUIRE(parsed_manifest.value().registry_path == ".openocean/registry.json");

    BlueprintAsset asset;
    asset.asset_id = asset_id;
    asset.display_name = "Main Blueprint";
    asset.document = document_fixture();
    asset.dependencies.push_back(AssetReference{
        .asset_id = dependency_id,
        .expected_type = "blueprint",
        .pinned_digest = "xxh256:dependency",
    });
    REQUIRE(asset.validate().ok());

    auto parsed_asset = BlueprintAsset::from_json(asset.to_json());
    REQUIRE(parsed_asset.ok());
    REQUIRE(parsed_asset.value().asset_id == asset_id);
    REQUIRE(parsed_asset.value().document.content_digest == asset.document.content_digest);
    REQUIRE(parsed_asset.value().dependencies.size() == 1);
    REQUIRE(parsed_asset.value().dependencies.front().asset_id == dependency_id);

    auto encoded = nlohmann::json::parse(asset.to_json());
    encoded["document"]["content_digest"] = "xxh256:tampered";
    REQUIRE(BlueprintAsset::from_json(encoded.dump()).is_error());
}

TEST_CASE("Project asset contracts reject malformed identity and duplicate dependencies",
          "[unit][project][contracts][defensive]") {
    BlueprintProjectManifest manifest;
    manifest.project_id = AssetId::parse("11111111-1111-4111-8111-111111111111").value();
    manifest.name = std::string("bad\0name", 8);
    REQUIRE(manifest.validate().is_error());

    const auto id = AssetId::parse("22222222-2222-4222-8222-222222222222").value();
    BlueprintAsset asset;
    asset.asset_id = id;
    asset.display_name = "Duplicate dependency";
    asset.document = document_fixture();
    asset.dependencies.push_back(AssetReference{.asset_id = id,
                                                .expected_type = {},
                                                .pinned_digest = {}});
    asset.dependencies.push_back(AssetReference{.asset_id = id,
                                                .expected_type = {},
                                                .pinned_digest = {}});
    REQUIRE(asset.validate().is_error());
}
