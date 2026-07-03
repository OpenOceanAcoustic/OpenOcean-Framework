#include "openocean/core/parameter/parameter_set.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace openocean::core;

TEST_CASE("ParameterSet: empty keys and missing lookups are defensive",
          "[core][parameter][defensive]") {
    ParameterSet ps;
    ps.set("", Value::from_int64(1));

    REQUIRE(ps.empty());
    REQUIRE(ps.get_path("") == nullptr);
    REQUIRE(ps.get_path("missing.path") == nullptr);

    auto fallback = ps.get_or("missing", Value::from_string("fallback"));
    REQUIRE(fallback.as_string() != nullptr);
    REQUIRE(*fallback.as_string() == "fallback");
}

TEST_CASE("ParameterSet: nested parameter set supports dotted path lookup",
          "[core][parameter]") {
    auto nested = std::make_shared<ParameterSet>();
    nested->set("inner", Value::from_float64(42.5));

    ParameterSet root;
    root.set_parameter_set("outer", nested);

    const auto* value = root.get_path("outer.inner");
    REQUIRE(value != nullptr);
    REQUIRE(value->as_float64() != nullptr);
    REQUIRE(*value->as_float64() == Catch::Approx(42.5));
    REQUIRE(root.get_path("outer.missing") == nullptr);
}

TEST_CASE("ParameterSet: nested insertion ignores invalid key or object",
          "[core][parameter][defensive]") {
    ParameterSet root;
    root.set_parameter_set("", std::make_shared<ParameterSet>());
    root.set_parameter_set("null", nullptr);

    REQUIRE(root.empty());
}

TEST_CASE("ParameterSet: parser stops safely on malformed JSON",
          "[core][parameter][defensive]") {
    REQUIRE(ParameterSet::from_json("").empty());
    REQUIRE(ParameterSet::from_json("[]").empty());
    REQUIRE(ParameterSet::from_json("{\"unterminated").empty());
    REQUIRE(ParameterSet::from_json("{\"a\" 1}").empty());
    REQUIRE(ParameterSet::from_json("{\"a\":").empty());

    auto partial = ParameterSet::from_json("{\"a\":1,\"b\":true}");
    REQUIRE(partial.contains("a"));
    REQUIRE(partial.contains("b"));
}
