#include <catch2/catch_test_macros.hpp>

#include "openocean/core/field_path.hpp"
using namespace openocean::core;
TEST_CASE("Field paths preserve literal keys and array indices", "[structured][path]") {
    auto path = FieldPath::from_json(nlohmann::json::array({"a.b", 0, "0"}));
    REQUIRE(path.ok());
    nlohmann::json value = {{"a.b", nlohmann::json::array({{{"0", 42}}})}};
    REQUIRE(path.value().read(value).value() == 42);
    REQUIRE_FALSE(path.value().legacy_dot().ok());
    REQUIRE(path.value().to_json() == nlohmann::json::array({"a.b", 0, "0"}));
    auto wrong = FieldPath::from_json(nlohmann::json::array({"a.b", "0"}));
    REQUIRE_FALSE(wrong.value().read(value).ok());
    REQUIRE(FieldPath::root().read(value).value() == value);
}
TEST_CASE("Path assignments are atomic and bounded", "[structured][path]") {
    nlohmann::json value = {{"items", nlohmann::json::array({1})}};
    const auto before = value;
    auto sparse = FieldPath::from_json(nlohmann::json::array({"items", 1000000}));
    REQUIRE_FALSE(sparse.value().assign(value, 2, true).ok());
    REQUIRE(value == before);
    auto append = FieldPath::from_json(nlohmann::json::array({"items", 1}));
    REQUIRE(append.value().assign(value, 2, true).ok());
    REQUIRE(value["items"] == nlohmann::json::array({1, 2}));
    REQUIRE_FALSE(FieldPath::from_json(nlohmann::json::array({-1})).ok());
    REQUIRE_FALSE(FieldPath::parse_legacy_dot("a..b").ok());
}
