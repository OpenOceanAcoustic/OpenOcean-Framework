#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <memory>

#include "openocean/core/parameter/parameter_set.hpp"

using namespace openocean::core;

TEST_CASE("ParameterSet: empty keys and missing lookups are defensive",
          "[core][parameter][defensive]") {
    ParameterSet ps;
    REQUIRE_THROWS_AS(ps.set("", Value::from_int64(1)), std::invalid_argument);

    REQUIRE(ps.empty());
    REQUIRE(ps.get_path("") == nullptr);
    REQUIRE(ps.get_path("missing.path") == nullptr);

    auto fallback = ps.get_or("missing", Value::from_string("fallback"));
    const auto* fallback_text = fallback.as_string();
    if (fallback_text == nullptr) {
        FAIL("Fallback must be a string");
        return;
    }
    REQUIRE(*fallback_text == "fallback");
}

TEST_CASE("ParameterSet: nested parameter set supports dotted path lookup", "[core][parameter]") {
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
    REQUIRE_THROWS_AS(root.set_parameter_set("", std::make_shared<ParameterSet>()),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(root.set_parameter_set("null", nullptr), std::invalid_argument);

    REQUIRE(root.empty());
}

TEST_CASE("ParameterSet rejects an entire malformed document without partial success",
          "[core][parameter][defensive]") {
    for (const std::string input :
         {"", "[]", "{\"unterminated", "{\"a\" 1}", "{\"a\":", "{\"a\":1,\"b\":[1,bad]}",
          "{\"a\":1,\"a\":2}", "{\"\":1}", "{\"a\":18446744073709551616}", "{\"a\":1} trailing"}) {
        INFO(input);
        REQUIRE(ParameterSet::parse_json(input).is_error());
        REQUIRE_THROWS_AS(ParameterSet::from_json(input), std::invalid_argument);
    }
    auto valid = ParameterSet::parse_json("{\"a\":1,\"b\":true}");
    REQUIRE(valid.ok());
    REQUIRE(valid.value().contains("a"));
    REQUIRE(valid.value().contains("b"));
}

TEST_CASE("ParameterSet preserves escaped keys arrays and multilevel nested values",
          "[core][parameter][json]") {
    auto leaf = std::make_shared<ParameterSet>();
    leaf->set("value", Value::from_string("quoted\"\nvalue"));
    auto middle = std::make_shared<ParameterSet>();
    middle->set_parameter_set("child", leaf);
    ParameterSet original;
    original.set_parameter_set("parent", middle);
    original.set("escaped\"\\\nkey", Value::from_string_array({"a,b", "}[]", "水声"}));
    original.set("integers", Value::from_int64_array({1, 2, 3}));
    original.set("floats", Value::from_float64_array({1.0, 2.25}));
    original.set("empty", Value::from_string_array({}));
    const auto parsed = ParameterSet::from_json(original.to_json());
    REQUIRE(parsed == original);
    const auto* nested = parsed.get_path("parent.child.value");
    if (nested == nullptr) {
        FAIL("Nested value must exist");
        return;
    }
    const auto* nested_text = nested->as_string();
    if (nested_text == nullptr) {
        FAIL("Nested value must be a string");
        return;
    }
    REQUIRE(*nested_text == "quoted\"\nvalue");
    ParameterSet malformed;
    malformed.set("child", Value::from_string("{broken}"));
    REQUIRE(malformed.get_path("child.value") == nullptr);
}
