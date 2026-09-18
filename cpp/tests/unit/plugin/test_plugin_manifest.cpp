#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "openocean/plugin/manifest.hpp"

using namespace openocean::plugin;

namespace {
constexpr const char* kManifest = R"json({
  "plugin_id":"example.compute", "name":"Example Compute", "version":"1.0.0",
  "abi_version":"openocean.process.abi.v1",
  "runtime_requirements":[{"name":"openocean.runtime","version_constraint":">=0.20"}],
  "nodes":[
    {"id":"Example.Compute","display_name":"Compute","input_schemas":["example.request.v1"],
     "output_schemas":["example.result.v1"],"input_modes":["memory"],"streaming_modes":["none"]},
    {"id":"Example.Adapter","display_name":"Adapter","input_schemas":["example.result.v1"],
     "output_schemas":["openocean.artifact.v1"],"input_modes":["memory"],"streaming_modes":["none"]}
  ]
})json";

PluginManifest manifest() { return PluginManifest::from_json(kManifest); }
}  // namespace

TEST_CASE("PluginManifest parses domain-neutral node contracts", "[unit][plugin]") {
    const auto parsed = manifest();
    REQUIRE(parsed.plugin_id == "example.compute");
    REQUIRE(parsed.nodes.size() == 2);
    REQUIRE(parsed.find_node("Example.Compute") != nullptr);
    REQUIRE(parsed.find_node("Example.Compute")->output_schemas ==
            std::vector<std::string>{"example.result.v1"});
}

TEST_CASE("PluginManifest JSON and YAML round-trip", "[unit][plugin][yaml]") {
    const auto original = manifest();
    REQUIRE(PluginManifest::from_json(original.to_json()) == original);
    const auto yaml = original.to_yaml();
    REQUIRE_FALSE(yaml.empty());
    REQUIRE(PluginManifest::from_yaml(yaml) == original);
}

TEST_CASE("PluginManifest validator checks identity and unique node ids", "[unit][plugin]") {
    PluginManifestValidator validator;
    REQUIRE(validator.validate(manifest()).ok());
    auto invalid = manifest();
    invalid.nodes.push_back(invalid.nodes.front());
    REQUIRE_FALSE(validator.validate(invalid).ok());
    REQUIRE_THROWS_AS(PluginManifest::from_yaml("plugin_id: ["), std::invalid_argument);
}

TEST_CASE("PluginManifest registry distinguishes versions", "[unit][plugin]") {
    PluginManifestRegistry registry;
    REQUIRE(registry.register_manifest(manifest()).ok());
    auto second = manifest();
    second.version = "1.1.0";
    REQUIRE(registry.register_manifest(std::move(second)).ok());
    REQUIRE(registry.size() == 2);
    REQUIRE(registry.find_latest_manifest("example.compute")->version == "1.1.0");
    REQUIRE_FALSE(registry.register_manifest(manifest()).ok());
}
