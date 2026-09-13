#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "openocean/io/yaml.hpp"

using namespace openocean;

TEST_CASE("YAML conversion preserves scalar, array, and object semantics",
          "[unit][yaml][defensive]") {
    const auto converted = io::yaml_to_json(R"(
enabled: true
count: 42
signed_count: -7
ratio: 1.25
name: openocean
items:
  - 1
  - false
  - text
nested:
  value: null
)");

    REQUIRE(converted.ok());
    REQUIRE(converted.value().at("enabled") == true);
    REQUIRE(converted.value().at("count") == 42);
    REQUIRE(converted.value().at("signed_count") == -7);
    REQUIRE(converted.value().at("ratio") == 1.25);
    REQUIRE(converted.value().at("name") == "openocean");
    REQUIRE(converted.value().at("items").is_array());
    REQUIRE(converted.value().at("nested").at("value").is_null());

    const auto yaml = io::json_to_yaml(converted.value());
    REQUIRE(yaml.ok());
    REQUIRE_FALSE(yaml.value().empty());

    const auto round_trip = io::yaml_to_json(yaml.value());
    REQUIRE(round_trip.ok());
    REQUIRE(round_trip.value().at("enabled") == true);
    REQUIRE(round_trip.value().at("items").size() == 3);
}

TEST_CASE("YAML conversion rejects syntax errors and unsupported JSON values",
          "[unit][yaml][defensive]") {
    const auto syntax = io::yaml_to_json("key: [unterminated");
    REQUIRE(syntax.is_error());
    REQUIRE(syntax.status().code() == ErrorCode::kYamlSyntax);

    nlohmann::json unsupported = nlohmann::json::binary({1, 2, 3});
    const auto emitted = io::json_to_yaml(unsupported);
    REQUIRE_FALSE(emitted.ok());
}
