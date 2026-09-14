#include <catch2/catch_test_macros.hpp>

#include "openocean/core/parameter/parameter_set.hpp"
#include "openocean/core/quantity/quantity.hpp"
#include "openocean/core/spatial/geo_point.hpp"
#include "openocean/core/tensor/tensor.hpp"
using namespace openocean::core;
TEST_CASE("Core codecs round trip structured values and reject partial malformed inputs",
          "[core][structured]") {
    const Quantity q(1.2345678901234567, Unit::custom(1, 2, -3, 4, 5, 6));
    auto quantity = Quantity::parse_json(q.to_json());
    REQUIRE(quantity.ok());
    REQUIRE(quantity.value() == q);
    REQUIRE(Quantity::parse_json("{\"value\": 1, \"unit\": \"bogus\"}").is_error());
    REQUIRE(Quantity::parse_json("{\"value\":1,\"value\":2,\"unit\":\"m\"}").is_error());
    REQUIRE(Quantity::parse_json("{\"value\":\"1\",\"unit\":\"m\"}").is_error());
    for (const auto& coordinate : {Coordinate::utm(1, false), Coordinate::utm(60, true),
                                   Coordinate::cartesian("frame\"\\\n海洋")}) {
        auto parsed = Coordinate::parse_json(coordinate.to_json());
        REQUIRE(parsed.ok());
        REQUIRE(parsed.value() == coordinate);
        const auto point = GeoPoint::xyz(1.2345678901234567, 2.0, 3.0, coordinate);
        auto roundtrip = GeoPoint::parse_json(point.to_json());
        REQUIRE(roundtrip.ok());
        REQUIRE(roundtrip.value() == point);
    }
    REQUIRE(Coordinate::parse_json("{\"type\":\"xWGS84x\"}").is_error());
    REQUIRE(Coordinate::parse_json("{\"type\":\"UTM\",\"zone\":0,\"north\":true}").is_error());
    REQUIRE(GeoPoint::parse_json("{\"lat\":1,\"lon\":2}").is_error());
    auto legacy = Coordinate::parse_json("{\"type\":\"UTM Zone 17S\"}");
    REQUIRE(legacy.ok());
    REQUIRE(legacy.value() == Coordinate::utm(17, false));
}
TEST_CASE("Tensor codec states metadata semantics and refuses malformed allocation",
          "[core][structured]") {
    Tensor original({2, 0, 3}, TensorDType::kInt64, Unit::kilograms(), "frame\"\\");
    auto descriptor = TensorDescriptor::parse_json(original.to_json());
    REQUIRE(descriptor.ok());
    REQUIRE(descriptor.value().shape == original.shape());
    REQUIRE(descriptor.value().element_count == 0);
    auto meta = Tensor({2}, TensorDType::kFloat64).to_json_object();
    auto imported = Tensor::from_json_object(meta);
    REQUIRE(imported.ok());
    REQUIRE(imported.value().float64_data()[0] == 0.0);
    meta["size"] = 3;
    REQUIRE(Tensor::from_json_object(meta).is_error());
    meta["size"] = 2;
    meta["dtype"] = "mystery";
    REQUIRE(Tensor::from_json_object(meta).is_error());
    meta["dtype"] = "float64";
    meta["shape"] = {-1};
    REQUIRE(Tensor::from_json_object(meta).is_error());
    meta["shape"] = {INT64_MAX, 2};
    REQUIRE(Tensor::from_json_object(meta).is_error());
    meta["shape"] = {3000000};
    meta["size"] = 3000000;
    REQUIRE(TensorDescriptor::from_json_object(meta).ok());
    REQUIRE(Tensor::from_json_object(meta).is_error());
}
TEST_CASE("Parameter trees own children preserve literal strings and use typed paths",
          "[core][structured]") {
    auto parsed = ParameterSet::parse_json(
        R"({"a.b":{"values":[1,2]},"literal":"{\"x\":1}","other":{"value":7}})");
    REQUIRE(parsed.ok());
    auto& tree = parsed.value();
    auto path =
        FieldPath::from_segments({FieldPathSegment::key("a.b"), FieldPathSegment::key("values"),
                                  FieldPathSegment::index(1)});
    REQUIRE(path.ok());
    auto value = tree.get_value(path.value());
    REQUIRE(value.ok());
    REQUIRE(*value.value().as_int64() == 2);
    REQUIRE(tree.get("literal")->as_string() != nullptr);
    REQUIRE(tree.get_path("literal.x") == nullptr);
    const auto* retained = tree.get_path("other.value");
    REQUIRE(retained != nullptr);
    REQUIRE(tree.get_path("a.b.values") == nullptr);
    REQUIRE(*retained->as_int64() == 7);
    auto copy = tree;
    REQUIRE(tree.assign(path.value(), 3).ok());
    REQUIRE(copy != tree);
    const auto before = tree.to_json_object();
    REQUIRE_FALSE(tree.assign(path.value(), true).ok());
    REQUIRE(tree.to_json_object() == before);
    auto legacy = ParameterSet::parse_legacy_nested_json(R"({"child":"{\"value\":9}"})");
    REQUIRE(legacy.ok());
    REQUIRE(*legacy.value().get_path("child.value")->as_int64() == 9);
    auto child = std::make_shared<ParameterSet>();
    child->set("v", Value::from_int64(4));
    tree.set_parameter_set("child", child);
    child->set("v", Value::from_int64(8));
    REQUIRE(*tree.get_path("child.v")->as_int64() == 4);
    REQUIRE(ParameterSet::from_json(tree.to_json()) == tree);
}
