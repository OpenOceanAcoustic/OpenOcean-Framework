#include <catch2/catch_test_macros.hpp>
#include <limits>

#include "openocean/identity/semantic_value.hpp"
using namespace openocean;
TEST_CASE("Semantic identity preserves structure without delimiter collisions",
          "[structured][identity]") {
    auto left = identity::fingerprint_value("test", nlohmann::json::array({"a|b", "c"}));
    auto right = identity::fingerprint_value("test", nlohmann::json::array({"a", "b|c"}));
    REQUIRE(left.ok());
    REQUIRE(right.ok());
    REQUIRE(left.value() != right.value());
    auto object = identity::fingerprint_value("test", nlohmann::json{{"b", 2}, {"a", 1}});
    auto reordered = identity::fingerprint_value("test", nlohmann::json{{"a", 1}, {"b", 2}});
    REQUIRE(object.value() == reordered.value());
    auto domain = identity::fingerprint_value("other", nlohmann::json{{"a", 1}, {"b", 2}});
    REQUIRE(domain.value() != object.value());
    auto integer = identity::fingerprint_value("number", 1);
    auto floating = identity::fingerprint_value("number", 1.0);
    REQUIRE(integer.value() != floating.value());
    REQUIRE_FALSE(
        identity::fingerprint_value("number", std::numeric_limits<double>::infinity()).ok());
}
