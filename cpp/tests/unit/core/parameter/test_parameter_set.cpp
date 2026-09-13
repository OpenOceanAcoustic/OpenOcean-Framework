/// @file test_parameter_set.cpp — ParameterSet 全覆盖测试（透明哈希 + path + round-trip）。
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>

#include "openocean/core/parameter/parameter_set.hpp"

using namespace openocean::core;

TEST_CASE("ParameterSet: set/get 基本", "[core][parameter]") {
    ParameterSet ps;
    ps.set("freq", Value::from_float64(15000.0));
    auto* v = ps.get("freq");
    REQUIRE(v != nullptr);
    REQUIRE(*v->as_float64() == Catch::Approx(15000.0));
    REQUIRE(ps.get("missing") == nullptr);
}
TEST_CASE("ParameterSet: 透明哈希 string_view 查找", "[core][parameter]") {
    ParameterSet ps;
    ps.set("key", Value::from_int64(1));
    std::string_view sv = "key";
    REQUIRE(ps.get(sv) != nullptr);  // 零分配查找
}
TEST_CASE("ParameterSet: contains/keys/erase/clear", "[core][parameter]") {
    ParameterSet ps;
    ps.set("a", Value::from_int64(1));
    REQUIRE(ps.contains("a"));
    REQUIRE_FALSE(ps.contains("b"));
    REQUIRE(ps.erase("a") == true);
    REQUIRE(ps.empty());
    ps.set("x", Value::from_int64(1));
    ps.clear();
    REQUIRE(ps.empty());
}
TEST_CASE("ParameterSet: JSON round-trip", "[core][parameter]") {
    ParameterSet ps;
    ps.set("f", Value::from_float64(1500.0));
    ps.set("s", Value::from_string("test"));
    auto p2 = ParameterSet::from_json(ps.to_json());
    auto* f = p2.get("f");
    auto* s = p2.get("s");
    if (f == nullptr || s == nullptr) {
        FAIL("Round-trip must retain both parameter keys");
        return;
    }
    const auto* number = f->as_float64();
    const auto* text = s->as_string();
    if (number == nullptr || text == nullptr) {
        FAIL("Round-trip must retain parameter value types");
        return;
    }
    REQUIRE(*number == Catch::Approx(1500.0));
    const auto actual = *text;
    REQUIRE(actual.size() == 4);
    REQUIRE(actual[0] == 't');
    REQUIRE(actual[1] == 'e');
    REQUIRE(actual[2] == 's');
    REQUIRE(actual[3] == 't');
}
TEST_CASE("ParameterSet: 覆盖已存在键", "[core][parameter]") {
    ParameterSet ps;
    ps.set("v", Value::from_int64(1));
    ps.set("v", Value::from_int64(2));
    REQUIRE(*ps.get("v")->as_int64() == 2);
    REQUIRE(ps.size() == 1);
}
TEST_CASE("ParameterSet: 1000 参数大容量", "[core][parameter]") {
    ParameterSet ps;
    for (int i = 0; i < 1000; ++i) ps.set("p" + std::to_string(i), Value::from_int64(i));
    REQUIRE(ps.size() == 1000);
}
