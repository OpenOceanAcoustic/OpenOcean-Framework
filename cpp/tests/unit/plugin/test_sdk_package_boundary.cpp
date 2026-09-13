#include <catch2/catch_test_macros.hpp>

#include "openocean/plugin/sdk.hpp"

TEST_CASE("Package SDK can construct and serialize a plugin without linking Runtime or Engine",
          "[unit][sdk][boundary]") {
    const auto package = openocean::plugin::build_arithmetic_example_plugin_package();
    REQUIRE(package.ok());
    REQUIRE_FALSE(package.spec.plugin_id.empty());
    REQUIRE_FALSE(package.stubs.descriptors.empty());
}
