#include "openocean/project/asset_registry.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;
using namespace openocean::project;

namespace {

AssetId id(std::string_view value) {
    return AssetId::parse(value).value();
}

AssetRegistryEntry entry(std::string_view asset_id,
                         std::string path,
                         std::string digest = "xxh256:document") {
    return AssetRegistryEntry{
        .asset_id = id(asset_id),
        .relative_path = std::move(path),
        .asset_type = "blueprint",
        .document_digest = std::move(digest),
        .revision = 2,
        .dependencies = {},
        .deleted = false,
    };
}

}  // namespace

TEST_CASE("AssetRegistry round-trips stable entries and reverse dependencies",
          "[unit][project][registry]") {
    const auto first_id = id("11111111-1111-4111-8111-111111111111");
    const auto second_id = id("22222222-2222-4222-8222-222222222222");
    auto first = entry(first_id.value(), "Assets/Blueprints/first.oobp.json");
    auto second = entry(second_id.value(), "Assets/Blueprints/second.oobp.json");
    second.dependencies.push_back(first_id);

    AssetRegistry registry;
    REQUIRE(registry.insert(first).ok());
    REQUIRE(registry.insert(second).ok());
    REQUIRE(registry.validate().ok());
    REQUIRE(registry.find(first_id) != nullptr);
    REQUIRE(registry.dependencies_of(second_id) == std::vector<AssetId>{first_id});
    REQUIRE(registry.dependents_of(first_id) == std::vector<AssetId>{second_id});

    auto parsed = AssetRegistry::from_json(registry.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().entries().size() == 2);
    REQUIRE(parsed.value().to_json() == registry.to_json());
}

TEST_CASE("AssetRegistry rejects duplicate identity path and invalid dependencies",
          "[unit][project][registry][defensive]") {
    const auto first_id = id("11111111-1111-4111-8111-111111111111");
    const auto second_id = id("22222222-2222-4222-8222-222222222222");
    AssetRegistry registry;
    REQUIRE(registry.insert(entry(first_id.value(), "Assets/Blueprints/first.oobp.json")).ok());
    REQUIRE(registry.insert(entry(first_id.value(), "Assets/Blueprints/other.oobp.json")).is_error());
    REQUIRE(registry.insert(entry(second_id.value(), "assets/blueprints/FIRST.oobp.json")).is_error());

    auto dangling = entry(second_id.value(), "Assets/Blueprints/second.oobp.json");
    dangling.dependencies.push_back(id("33333333-3333-4333-8333-333333333333"));
    REQUIRE(registry.insert(std::move(dangling)).ok());
    REQUIRE(registry.validate().is_error());
}

TEST_CASE("AssetRegistry rejects non-project relative paths and corrupt JSON",
          "[unit][project][registry][path]") {
    AssetRegistry registry;
    REQUIRE(registry.insert(entry("11111111-1111-4111-8111-111111111111",
                                  "../escape.oobp.json")).is_error());
    REQUIRE(registry.insert(entry("22222222-2222-4222-8222-222222222222",
                                  "C:/outside.oobp.json")).is_error());
    REQUIRE(AssetRegistry::from_json("{broken").is_error());
    REQUIRE(AssetRegistry::from_json(
                R"({"format":"openocean.asset_registry","format_version":"one","entries":[]})")
                .is_error());
}

TEST_CASE("AssetRegistry rejects self dependencies and dependency cycles",
          "[unit][project][registry][dependency]") {
    const auto first_id = id("11111111-1111-4111-8111-111111111111");
    const auto second_id = id("22222222-2222-4222-8222-222222222222");

    AssetRegistry self_registry;
    auto self = entry(first_id.value(), "Assets/Blueprints/self.oobp.json");
    self.dependencies.push_back(first_id);
    REQUIRE(self_registry.insert(std::move(self)).ok());
    REQUIRE(self_registry.validate().is_error());

    AssetRegistry cyclic_registry;
    auto first = entry(first_id.value(), "Assets/Blueprints/first.oobp.json");
    auto second = entry(second_id.value(), "Assets/Blueprints/second.oobp.json");
    first.dependencies.push_back(second_id);
    second.dependencies.push_back(first_id);
    REQUIRE(cyclic_registry.insert(std::move(first)).ok());
    REQUIRE(cyclic_registry.insert(std::move(second)).ok());
    REQUIRE(cyclic_registry.validate().is_error());
}
