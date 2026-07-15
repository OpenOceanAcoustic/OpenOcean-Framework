#include "openocean/types/type_registry.hpp"
#include "openocean/types/type_relation.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean::types;

namespace {

PinType tensor_type(std::string id = "openocean.tensor.float64",
                    std::string schema = "openocean.tensor.v1") {
    PinType type;
    type.id = std::move(id);
    type.schema_id = std::move(schema);
    type.contract_version = 1;
    type.unit = UnitConstraint{.unit_id = "m", .required = true};
    type.coordinate_frame = "world";
    type.sampling = SamplingConstraint{.sample_rate_hz = 100.0,
                                       .frame_size = 64,
                                       .time_reference = "simulation"};
    return type;
}

TypeCheckContext context() {
    return {.from_node_id = "source", .from_pin_id = "out",
            .to_node_id = "target", .to_pin_id = "in", .adapter_id = "adapter"};
}

}  // namespace

TEST_CASE("PinType validates generic canonical contracts", "[unit][types]") {
    PinType malformed;
    malformed.unit.required = true;
    const auto invalid = validate_pin_type(malformed);
    REQUIRE_FALSE(invalid.ok());
    REQUIRE(invalid.diagnostics.size() == 3);
    REQUIRE(validate_pin_type(tensor_type()).ok());
}

TEST_CASE("PinType constraints are generic and deterministic", "[unit][types]") {
    const UnitConstraint metres{.unit_id = "m", .required = true};
    REQUIRE(metres.compatible_with(UnitConstraint{}));
    REQUIRE(metres.compatible_with(metres));
    REQUIRE_FALSE(metres.compatible_with(UnitConstraint{.unit_id = "s", .required = true}));

    const SamplingConstraint sampled{.sample_rate_hz = 100.0,
                                     .frame_size = 64,
                                     .time_reference = "simulation"};
    REQUIRE_FALSE(sampled.empty());
    REQUIRE(sampled.compatible_with(sampled));
    REQUIRE_FALSE(sampled.compatible_with(
        SamplingConstraint{.sample_rate_hz = 200.0, .frame_size = 64, .time_reference = {}}));
}

TEST_CASE("PinType compatibility reports schema version unit frame and sampling mismatches",
          "[unit][types]") {
    auto source = tensor_type();
    auto target = tensor_type();
    target.schema_id = "other.schema";
    target.contract_version = 2;
    target.unit.unit_id = "s";
    target.coordinate_frame = "local";
    target.sampling.sample_rate_hz = 200.0;

    const auto result = TypeRelation::check(source, target, context());
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 5);
    REQUIRE(result.diagnostics[0].code == "OO-TYPES-REL-001");
    REQUIRE(result.diagnostics[1].code == "OO-TYPES-REL-002");
    REQUIRE(result.diagnostics[2].code == "OO-TYPES-REL-005");
    REQUIRE(result.diagnostics[3].code == "OO-TYPES-REL-006");
    REQUIRE(result.diagnostics[4].code == "OO-TYPES-REL-008");
}

TEST_CASE("TypeRegistry supports explicit generic adapters", "[unit][types]") {
    TypeRegistry registry;
    REQUIRE(registry.register_type(tensor_type("vendor.source", "vendor.source.v1")).ok());
    REQUIRE(registry.register_type(tensor_type("vendor.target", "vendor.target.v1")).ok());
    REQUIRE_FALSE(registry.register_type(tensor_type("vendor.source", "vendor.source.v1")).ok());
    REQUIRE(registry.register_conversion({.id = "vendor.adapter",
                                          .from_type_id = "vendor.source",
                                          .to_type_id = "vendor.target",
                                          .explicit_node_required = true,
                                          .conversion_node_manifest_id = "Vendor.Adapter",
                                          .suggestion = {}}));

    const auto result = registry.check_connection("vendor.source", "vendor.target", context());
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.requires_explicit_conversion);
    REQUIRE(result.diagnostics.front().code == "OO-TYPES-REL-009");
    registry.clear();
    REQUIRE(registry.size() == 0);
}

TEST_CASE("TypeRegistry rejects missing type ids", "[unit][types][defensive]") {
    TypeRegistry registry;
    const auto result = registry.check_connection("missing", "also-missing", context());
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 2);
}
