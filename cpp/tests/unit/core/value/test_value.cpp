/// @file test_value.cpp — Value + ValueType + ValuePolicy + ValueFactory + ValueSerializer
/// 全覆盖测试。
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>

#include "openocean/core/value/value.hpp"
#include "openocean/core/value/value_factory.hpp"
#include "openocean/core/value/value_policy.hpp"
#include "openocean/core/value/value_serializer.hpp"
#include "openocean/core/value/value_type.hpp"

using namespace openocean::core;

TEST_CASE("ValueType: to_string 覆盖全部类型", "[core][value]") {
    REQUIRE(to_string(ValueType::kNull) == "Null");
    REQUIRE(to_string(ValueType::kBool) == "Bool");
    REQUIRE(to_string(ValueType::kInt64) == "Int64");
    REQUIRE(to_string(ValueType::kFloat64) == "Float64");
    REQUIRE(to_string(ValueType::kString) == "String");
    REQUIRE(to_string(ValueType::kFloat64Array) == "Float64Array");
    REQUIRE(to_string(ValueType::kInt64Array) == "Int64Array");
    REQUIRE(to_string(ValueType::kStringArray) == "StringArray");
}
TEST_CASE("Value: 默认构造 + 所有类型工厂", "[core][value]") {
    Value v;
    REQUIRE(v.is_null());
    REQUIRE(Value::from_bool(true).type() == ValueType::kBool);
    REQUIRE(Value::from_int64(-42).type() == ValueType::kInt64);
    REQUIRE(Value::from_float64(3.14).type() == ValueType::kFloat64);
    REQUIRE(Value::from_string("hello").type() == ValueType::kString);
    REQUIRE(Value::from_float64_array({1, 2, 3}).type() == ValueType::kFloat64Array);
}
TEST_CASE("Value: 类型安全访问 + 不匹配返回nullptr", "[core][value]") {
    auto v = Value::from_int64(42);
    REQUIRE(*v.as_int64() == 42);
    REQUIRE(v.as_float64() == nullptr);
}
TEST_CASE("Value: value_or", "[core][value]") {
    REQUIRE(Value::from_float64(1.5).value_or(0.0) == Catch::Approx(1.5));
    REQUIRE(Value::null().value_or(99.0) == Catch::Approx(99.0));
}
TEST_CASE("Value: == != 跨类型比较", "[core][value]") {
    REQUIRE(Value::from_int64(1) == Value::from_int64(1));
    REQUIRE(Value::from_int64(1) != Value::from_float64(1.0));
}
TEST_CASE("Value: NaN 序列化为 null", "[core][value]") {
    auto v = Value::from_float64(std::numeric_limits<double>::quiet_NaN());
    REQUIRE(v.to_json() == "null");
}
TEST_CASE("ValuePolicy: 拒绝 NaN 创建", "[core][value]") {
    DefaultValueFactory f(ValuePolicy{.nan_behavior = ValuePolicy::NaNBehavior::kErrorOnCreate});
    auto r = f.create_float64(std::numeric_limits<double>::quiet_NaN());
    REQUIRE(r.is_error());
}
TEST_CASE("ValueFactory: 所有工厂方法", "[core][value]") {
    DefaultValueFactory f;
    REQUIRE(f.create_null().is_null());
    REQUIRE(f.create_bool(true).type() == ValueType::kBool);
    auto r = f.create_float64(1.0);
    REQUIRE(r.ok());
    REQUIRE(r.value().type() == ValueType::kFloat64);
    REQUIRE(f.create_string("s").type() == ValueType::kString);
}
TEST_CASE("ValueFactory: from_json round-trip 全部标量", "[core][value]") {
    DefaultValueFactory f;
    auto b = f.from_json("true");
    REQUIRE(b.ok());
    REQUIRE(*b.value().as_bool() == true);
    auto i = f.from_json("42");
    REQUIRE(i.ok());
    REQUIRE(*i.value().as_int64() == 42);
    auto d = f.from_json("3.14");
    REQUIRE(d.ok());
    REQUIRE(*d.value().as_float64() == Catch::Approx(3.14));
    auto s = f.from_json("\"hello\"");
    REQUIRE(s.ok());
    const auto* parsed_string = s.value().as_string();
    if (parsed_string == nullptr) {
        FAIL("Expected string value");
        return;
    }
    REQUIRE(*parsed_string == "hello");
    REQUIRE(f.from_json("null").value().is_null());
    // P0 修复：数组解析
    auto arr = f.from_json("[1.0, 2.0, 3.0]");
    REQUIRE(arr.ok());
    REQUIRE(arr.value().type() == ValueType::kFloat64Array);
    const auto* parsed_array = arr.value().as_float64_array();
    if (parsed_array == nullptr) {
        FAIL("Expected float64 array");
        return;
    }
    REQUIRE(parsed_array->size() == 3);
    // 无效 JSON
    REQUIRE(f.from_json("xyz").is_error());
}
TEST_CASE("ValueSerializer: JSON round-trip", "[core][value]") {
    JsonValueSerializer ser;
    auto v1 = Value::from_float64(1500.0);
    auto d1 = ser.deserialize(ser.serialize(v1));
    REQUIRE(d1.ok());
    REQUIRE(*d1.value().as_float64() == Catch::Approx(1500.0));

    auto v2 = Value::from_float64_array({10, 20, 30});
    auto d2 = ser.deserialize(ser.serialize(v2));
    REQUIRE(d2.ok());
    const auto* parsed_array = d2.value().as_float64_array();
    if (parsed_array == nullptr) {
        FAIL("Expected float64 array round-trip");
        return;
    }
    REQUIRE(parsed_array->size() == 3);
}

TEST_CASE("Value JSON retains all finite variants and escaping exactly", "[core][value][json]") {
    const std::vector<Value> values{
        Value::null(),
        Value::from_bool(true),
        Value::from_int64(INT64_MIN),
        Value::from_int64(INT64_MAX),
        Value::from_float64(-0.0),
        Value::from_float64(std::numeric_limits<double>::denorm_min()),
        Value::from_float64(std::numeric_limits<double>::max()),
        Value::from_float64(1.2345678901234567),
        Value::from_string(std::string("quote\" slash\\ \t\r\n\b\f") + std::string(1, '\0') +
                           "tail" + "水声"),
        Value::from_int64_array({INT64_MIN, 0, INT64_MAX}),
        Value::from_float64_array({1.0, 1.2345678901234567, 1e-300}),
        Value::from_string_array({"quote\"", "back\\slash", "line\n", "水声", ""}),
        Value::from_int64_array({}),
        Value::from_float64_array({}),
        Value::from_string_array({})};
    for (const auto& value : values) {
        INFO(value.to_json());
        const auto parsed = Value::from_json(value.to_json());
        REQUIRE(parsed.type() == value.type());
        REQUIRE(parsed == value);
    }
    REQUIRE(std::signbit(*Value::from_json("-0.0").as_float64()));
    REQUIRE(*Value::from_json("1e3").as_float64() == 1000.0);
    REQUIRE(Value::from_json(R"("\u6c34\u58f0")") == Value::from_string("水声"));
}

TEST_CASE("Value JSON rejects invalid input through every parsing entry",
          "[core][value][json][defensive]") {
    DefaultValueFactory factory;
    JsonValueSerializer serializer;
    for (const std::string input :
         {"",
          " ",
          "TRUE",
          "truejunk",
          "null junk",
          "42x",
          "01",
          "1.",
          "[1,broken,2]",
          "[1,]",
          "[1",
          "[1.0,2]",
          "[true]",
          "[null]",
          "[[1]]",
          "[1,\"x\"]",
          "{}",
          "{\"x\":1}",
          "9223372036854775808",
          "-9223372036854775809",
          "18446744073709551616",
          "[18446744073709551616]",
          "1e9999",
          "1e-9999",
          "\"bad\\x\"",
          "\"unterminated",
          "\"line\n\"",
          "\"\\ud800\"",
          "{\"$openocean.value\":\"Int64Array\",\"value\":[],\"value\":[]}"}) {
        INFO(input);
        REQUIRE(factory.from_json(input).is_error());
        REQUIRE(serializer.deserialize(input).is_error());
        REQUIRE_THROWS_AS(Value::from_json(input), std::invalid_argument);
    }
    REQUIRE(factory.from_json(std::string(66, '[') + "0" + std::string(66, ']')).is_error());
    REQUIRE_THROWS_AS(Value::from_float64(INFINITY).to_json(), std::invalid_argument);
    REQUIRE_THROWS_AS(Value::from_float64_array({1.0, INFINITY}).to_json(), std::invalid_argument);
}
