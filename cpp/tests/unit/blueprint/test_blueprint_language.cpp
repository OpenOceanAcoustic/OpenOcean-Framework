#include <catch2/catch_test_macros.hpp>

#include "openocean/blueprint/language.hpp"
#include "openocean/project/models.hpp"

namespace {

using namespace openocean;

project::AssetId asset_id(std::string_view value) {
    auto parsed = project::AssetId::parse(value);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

blueprint::BlueprintDocument empty_document() {
    blueprint::Graph graph;
    graph.id = "language.asset.graph";
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    return std::move(document).value();
}

}  // namespace

TEST_CASE("blueprint language contracts round trip typed callable assets",
          "[language][asset][unit]") {
    project::BlueprintAsset asset;
    asset.asset_id = asset_id("11111111-1111-4111-8111-111111111111");
    asset.asset_type = "function_blueprint";
    asset.display_name = "Add";
    asset.document = empty_document();
    asset.language.callable.kind = blueprint::CallableKind::kPureFunction;
    asset.language.callable.signature_id = "math.add";
    asset.language.callable.version = 1;
    asset.language.callable.parameters = {
        {.id = "left",
         .direction = blueprint::FunctionParameterDirection::kInput,
         .schema_id = "number.v1",
         .type_id = "float64",
         .required = true,
         .default_value = std::nullopt},
        {.id = "sum",
         .direction = blueprint::FunctionParameterDirection::kOutput,
         .schema_id = "number.v1",
         .type_id = "float64",
         .required = true,
         .default_value = std::nullopt},
    };

    REQUIRE(asset.validate().ok());
    const auto parsed = project::BlueprintAsset::from_json(asset.to_json());
    REQUIRE(parsed.ok());
    CHECK(parsed.value().format_version == 2);
    CHECK(parsed.value().asset_type == "function_blueprint");
    CHECK(parsed.value().language == asset.language);
}

TEST_CASE("blueprint asset v1 migrates to workflow asset v2", "[language][asset][migration]") {
    project::BlueprintAsset legacy;
    legacy.format_version = 1;
    legacy.asset_id = asset_id("22222222-2222-4222-8222-222222222222");
    legacy.asset_type = "blueprint";
    legacy.display_name = "Legacy";
    legacy.document = empty_document();

    const auto parsed = project::BlueprintAsset::from_json(legacy.to_json());
    REQUIRE(parsed.ok());
    CHECK(parsed.value().format_version == 2);
    CHECK(parsed.value().asset_type == "workflow_blueprint");
}

TEST_CASE("language contracts reject duplicate parameters and invalid bindings",
          "[language][asset][defensive]") {
    blueprint::BlueprintLanguageContract language;
    language.callable.kind = blueprint::CallableKind::kProcedure;
    language.callable.signature_id = "duplicate";
    language.callable.parameters = {
        {.id = "value",
         .direction = blueprint::FunctionParameterDirection::kInput,
         .schema_id = "number.v1",
         .type_id = "float64",
         .required = false,
         .default_value = std::nullopt},
        {.id = "value",
         .direction = blueprint::FunctionParameterDirection::kOutput,
         .schema_id = "number.v1",
         .type_id = "float64",
         .required = false,
         .default_value = std::nullopt},
    };
    CHECK_FALSE(language.validate("function_blueprint").ok());

    language = {};
    language.interface_bindings.push_back({
        .interface_asset_id = "33333333-3333-4333-8333-333333333333",
        .method_id = "run",
        .implementation_asset_id = "",
    });
    CHECK_FALSE(language.validate("workflow_blueprint").ok());
}

TEST_CASE("language node specification survives Graph JSON round trip",
          "[language][blueprint][unit]") {
    blueprint::Graph graph;
    graph.id = "language.graph";
    blueprint::Node call;
    call.id = "call.add";
    call.manifest_node_id = "Builtin.Language.Call";
    call.language.kind = blueprint::LanguageNodeKind::kCall;
    call.language.target_asset_id = "11111111-1111-4111-8111-111111111111";
    REQUIRE(graph.add_node(std::move(call)));

    const auto parsed = blueprint::Graph::from_json(graph.to_json());
    const auto* node = parsed.find_node("call.add");
    REQUIRE(node != nullptr);
    CHECK(node->language.kind == blueprint::LanguageNodeKind::kCall);
    CHECK(node->language.target_asset_id == "11111111-1111-4111-8111-111111111111");
}

TEST_CASE("Blueprint language enums cannot silently become a different operation",
          "[blueprint][language][defensive]") {
    using namespace openocean::blueprint;
    REQUIRE_THROWS(nlohmann::json({{"kind", "recursive_magic"}}).get<LanguageNodeSpec>());
    REQUIRE_THROWS(nlohmann::json({{"direction", "sideways"}}).get<FunctionParameter>());
    REQUIRE_THROWS(nlohmann::json({{"kind", "async_unknown"}}).get<FunctionSignature>());
    REQUIRE_THROWS(nlohmann::json({{"kind", "async_unknown"}}).get<InterfaceMethodSpec>());
}
