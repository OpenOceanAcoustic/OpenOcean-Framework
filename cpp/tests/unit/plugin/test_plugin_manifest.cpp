#include "openocean/plugin/manifest.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

using namespace openocean;
using namespace openocean::plugin;

namespace {

constexpr const char* kMockManifestJson = R"json(
{
  "plugin_id": "openocean.mock.sonar",
  "name": "OpenOcean Mock Sonar Nodes",
  "version": "0.1.0",
  "abi_version": "1",
  "runtime_requirements": [
    { "name": "openocean_core", "version_constraint": ">=0.1.0" }
  ],
  "nodes": [
    {
      "id": "RayPropagationMock",
      "display_name": "Ray Propagation Mock",
      "domain_role": "Propagation",
      "input_schemas": ["SourceState", "EnvironmentState"],
      "output_schemas": ["PropagationProduct"],
      "provided_capabilities": ["arrivals", "impulse_response"],
      "required_capabilities": [],
      "input_modes": ["memory", "offline_file"],
      "streaming_modes": ["none"],
      "physical_assumption": {
        "dimension": "2D",
        "domain": "time",
        "coherence": "coherent",
        "geometry": "range_depth",
        "boundary_model": "flat_surface",
        "min_frequency_hz": 100.0,
        "max_frequency_hz": 5000.0,
        "max_range_m": 50000.0
      }
    },
    {
      "id": "Beamformer",
      "display_name": "Beamformer",
      "domain_role": "Processing",
      "input_schemas": ["ArrayTimeSeries"],
      "output_schemas": ["ProcessingResult"],
      "provided_capabilities": ["doa_estimate"],
      "required_capabilities": ["array_timeseries"],
      "input_modes": ["memory"],
      "streaming_modes": ["input"]
    }
  ]
}
)json";

constexpr const char* kMockManifestYaml = R"yaml(
plugin_id: "openocean.mock.sonar"
name: "OpenOcean Mock Sonar Nodes"
version: "0.1.0"
abi_version: "1"
runtime_requirements:
  - name: "openocean_core"
    version_constraint: ">=0.1.0"
nodes:
  - id: "RayPropagationMock"
    display_name: "Ray Propagation Mock"
    domain_role: "Propagation"
    input_schemas: ["SourceState", "EnvironmentState"]
    output_schemas: ["PropagationProduct"]
    provided_capabilities: ["arrivals", "impulse_response"]
    required_capabilities: []
    input_modes: ["memory", "offline_file"]
    streaming_modes: ["none"]
    physical_assumption:
      dimension: "2D"
      domain: "time"
      coherence: "coherent"
      geometry: "range_depth"
      boundary_model: "flat_surface"
      min_frequency_hz: 100.0
      max_frequency_hz: 5000.0
      max_range_m: 50000.0
  - id: "Beamformer"
    display_name: "Beamformer"
    domain_role: "Processing"
    input_schemas: ["ArrayTimeSeries"]
    output_schemas: ["ProcessingResult"]
    provided_capabilities: ["doa_estimate"]
    required_capabilities: ["array_timeseries"]
    input_modes: ["memory"]
    streaming_modes: ["input"]
)yaml";

PluginManifest mock_manifest() {
    return PluginManifest::from_json(kMockManifestJson);
}

}  // namespace

TEST_CASE("PluginManifest: parses sonar mock manifest with M01 capability enum", "[unit][plugin]") {
    auto manifest = mock_manifest();

    REQUIRE(manifest.plugin_id == "openocean.mock.sonar");
    REQUIRE(manifest.nodes.size() == 2);

    auto* propagation = manifest.find_node("RayPropagationMock");
    REQUIRE(propagation != nullptr);
    REQUIRE(propagation->domain_role == core::DomainRole::kPropagation);
    REQUIRE(propagation->provides(core::Capability::kArrivals));
    REQUIRE(propagation->provides(core::Capability::kImpulseResponse));
    REQUIRE(propagation->input_modes.size() == 2);
}

TEST_CASE("PluginManifest: JSON round-trip preserves declaration semantics", "[unit][plugin]") {
    auto manifest = mock_manifest();
    auto parsed = PluginManifest::from_json(manifest.to_json());

    REQUIRE(parsed == manifest);
}

TEST_CASE("PluginManifest: YAML round-trip is backed by yaml-cpp", "[unit][plugin][yaml]") {
    auto manifest = PluginManifest::from_yaml(kMockManifestYaml);
    REQUIRE(manifest == mock_manifest());

    const auto yaml = manifest.to_yaml();
    REQUIRE_FALSE(yaml.empty());
    REQUIRE(yaml.find("\"1\"") != std::string::npos);

    auto reparsed = PluginManifest::from_yaml(yaml);
    REQUIRE(reparsed == manifest);

    PluginManifestValidator validator;
    REQUIRE(validator.validate(reparsed).ok());
}

TEST_CASE("PluginManifest: invalid YAML returns an empty manifest defensively",
          "[unit][plugin][yaml][defensive]") {
    auto manifest = PluginManifest::from_yaml("plugin_id: [");

    REQUIRE(manifest.plugin_id.empty());
    REQUIRE(manifest.nodes.empty());
}

TEST_CASE("PluginManifest: nlohmann ADL conversion preserves declaration semantics", "[unit][plugin]") {
    auto manifest = mock_manifest();
    nlohmann::json json = manifest;
    auto parsed = json.get<PluginManifest>();

    REQUIRE(parsed == manifest);
}

TEST_CASE("PluginManifestValidator: accepts complete mock manifest", "[unit][plugin]") {
    PluginManifestValidator validator;
    auto result = validator.validate(mock_manifest());

    REQUIRE(result.ok());
    REQUIRE(result.diagnostics.empty());
}

TEST_CASE("PluginManifestValidator: reports missing physical assumptions for propagation nodes", "[unit][plugin]") {
    auto manifest = mock_manifest();
    manifest.nodes[0].physical_assumption = {};

    PluginManifestValidator validator;
    auto result = validator.validate(manifest);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 1);
    REQUIRE(result.diagnostics[0].field_path == "nodes[0].physical_assumption");
}

TEST_CASE("PluginManifestValidator: reports unknown capability", "[unit][plugin]") {
    auto manifest = PluginManifest::from_json(R"({
      "plugin_id": "openocean.bad",
      "name": "Bad",
      "version": "0.1.0",
      "abi_version": "1",
      "nodes": [
        {
          "id": "BadNode",
          "domain_role": "Propagation",
          "provided_capabilities": ["telepathy"],
          "physical_assumption": { "dimension": "2D" }
        }
      ]
    })");

    PluginManifestValidator validator;
    auto result = validator.validate(manifest);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics[0].field_path == "nodes[0].provided_capabilities");
}

TEST_CASE("PluginManifestRegistry: registers manifests and finds nodes", "[unit][plugin]") {
    PluginManifestRegistry registry;
    REQUIRE(registry.register_manifest(mock_manifest()).ok());

    REQUIRE(registry.size() == 1);
    REQUIRE(registry.find_manifest("openocean.mock.sonar") != nullptr);
    REQUIRE(registry.find_node("Beamformer") != nullptr);

    auto duplicate = registry.register_manifest(mock_manifest());
    REQUIRE_FALSE(duplicate.ok());
}
