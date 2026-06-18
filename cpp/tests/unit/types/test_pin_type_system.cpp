#include "openocean/types/type_registry.hpp"
#include "openocean/types/type_relation.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;
using namespace openocean::types;

namespace {

PinType source_state_type() {
    PinType type;
    type.id = "acoustics.SourceState";
    type.schema_id = "SourceState";
    type.contract_version = 1;
    type.role = core::DomainRole::kSource;
    type.coordinate_frame = "world";
    return type;
}

PinType impulse_response_type() {
    PinType type;
    type.id = "acoustics.PropagationProduct.impulse_response";
    type.schema_id = "PropagationProduct";
    type.contract_version = 1;
    type.role = core::DomainRole::kPropagation;
    type.propagation_product = PropagationProductType::kImpulseResponse;
    type.provided_capabilities = core::Capability::kImpulseResponse;
    type.required_capabilities = core::Capability::kImpulseResponse;
    type.has_signal_domain = true;
    type.signal_domain = core::SignalDomain::kTimeDomain;
    type.coherence = CoherenceMode::kCoherent;
    type.unit = UnitConstraint{.unit_id = "Pa", .required = true};
    type.coordinate_frame = "range_depth";
    return type;
}

PinType pressure_field_type() {
    PinType type;
    type.id = "acoustics.PropagationProduct.pressure_field";
    type.schema_id = "PropagationProduct";
    type.contract_version = 1;
    type.role = core::DomainRole::kPropagation;
    type.propagation_product = PropagationProductType::kPressureField;
    type.provided_capabilities = core::Capability::kCoherentPressure;
    type.has_signal_domain = true;
    type.signal_domain = core::SignalDomain::kFrequencyDomain;
    type.coherence = CoherenceMode::kCoherent;
    type.unit = UnitConstraint{.unit_id = "Pa", .required = true};
    type.coordinate_frame = "range_depth";
    return type;
}

PinType array_timeseries_type() {
    PinType type;
    type.id = "signal.ArrayTimeSeries";
    type.schema_id = "ArrayTimeSeries";
    type.contract_version = 1;
    type.role = core::DomainRole::kSynthesis;
    type.provided_capabilities = core::Capability::kArrayTimeSeries;
    type.required_capabilities = core::Capability::kArrayTimeSeries;
    type.has_signal_domain = true;
    type.signal_domain = core::SignalDomain::kTimeDomain;
    type.unit = UnitConstraint{.unit_id = "Pa", .required = true};
    type.coordinate_frame = "array_local";
    type.sampling.sample_rate_hz = 48000.0;
    type.sampling.frame_size = 1024;
    return type;
}

TypeCheckContext context() {
    return TypeCheckContext{
        .from_node_id = "upstream",
        .from_pin_id = "out",
        .to_node_id = "downstream",
        .to_pin_id = "in",
        .adapter_id = "adapter",
    };
}

}  // namespace

TEST_CASE("PinType: validation rejects malformed canonical contracts", "[unit][types]") {
    PinType malformed;
    malformed.unit.required = true;

    auto result = validate_pin_type(malformed);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() >= 4);
    REQUIRE(result.diagnostics[0].field_path == "id");
}

TEST_CASE("TypeRegistry: registers unique canonical pin types", "[unit][types]") {
    TypeRegistry registry;
    REQUIRE(registry.register_type(source_state_type()).ok());
    REQUIRE(registry.size() == 1);
    REQUIRE(registry.find_type("acoustics.SourceState") != nullptr);

    auto duplicate = registry.register_type(source_state_type());
    REQUIRE_FALSE(duplicate.ok());
    REQUIRE(duplicate.diagnostics[0].code == "OO-TYPES-REG-001");
}

TEST_CASE("TypeRelation: accepts identical canonical contracts", "[unit][types]") {
    auto type = impulse_response_type();
    auto result = TypeRelation::check(type, type, context());

    REQUIRE(result.ok());
    REQUIRE(result.diagnostics.empty());
}

TEST_CASE("TypeRelation: rejects missing required capability with pin context", "[unit][types]") {
    auto source = pressure_field_type();
    auto target = impulse_response_type();

    auto result = TypeRelation::check(source, target, context());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics[0].node_id == "downstream");
    REQUIRE(result.diagnostics[0].pin_id == "in");
    REQUIRE(result.diagnostics[0].code == "OO-TYPES-REL-003");
}

TEST_CASE("TypeRelation: rejects unit, coordinate, signal, and sampling mismatches", "[unit][types]") {
    auto source = array_timeseries_type();
    auto target = array_timeseries_type();
    source.unit.unit_id = "dB";
    source.coordinate_frame = "world";
    source.signal_domain = core::SignalDomain::kFrequencyDomain;
    source.sampling.sample_rate_hz = 96000.0;

    auto result = TypeRelation::check(source, target, context());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 4);
    REQUIRE(result.diagnostics[0].code == "OO-TYPES-REL-004");
    REQUIRE(result.diagnostics[1].code == "OO-TYPES-REL-005");
    REQUIRE(result.diagnostics[2].code == "OO-TYPES-REL-006");
    REQUIRE(result.diagnostics[3].code == "OO-TYPES-REL-008");
}

TEST_CASE("TypeRegistry: explicit conversion rule reports conversion node requirement", "[unit][types]") {
    TypeRegistry registry;
    REQUIRE(registry.register_type(pressure_field_type()).ok());
    REQUIRE(registry.register_type(impulse_response_type()).ok());
    REQUIRE(registry.register_conversion(ConversionRule{
        .id = "pressure_to_impulse",
        .from_type_id = "acoustics.PropagationProduct.pressure_field",
        .to_type_id = "acoustics.PropagationProduct.impulse_response",
        .explicit_node_required = true,
        .conversion_node_manifest_id = "PressureFieldToImpulseResponse",
        .suggestion = "Insert PressureFieldToImpulseResponse before TimeDomainSynthesizer.",
    }));

    auto result = registry.check_connection("acoustics.PropagationProduct.pressure_field",
                                            "acoustics.PropagationProduct.impulse_response",
                                            context());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.requires_explicit_conversion);
    REQUIRE(result.diagnostics.size() == 1);
    REQUIRE(result.diagnostics[0].code == "OO-TYPES-REL-009");
    REQUIRE(result.diagnostics[0].suggestion.find("PressureFieldToImpulseResponse") != std::string::npos);
}

TEST_CASE("TypeRegistry: reports unregistered type ids defensively", "[unit][types]") {
    TypeRegistry registry;
    REQUIRE(registry.register_type(source_state_type()).ok());

    auto result = registry.check_connection("missing", "also_missing", context());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 2);
    REQUIRE(result.diagnostics[0].code == "OO-TYPES-REG-002");
    REQUIRE(result.diagnostics[1].code == "OO-TYPES-REG-003");
}
