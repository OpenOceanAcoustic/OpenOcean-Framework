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
    REQUIRE(result.diagnostics.size() == 3);
    REQUIRE(result.diagnostics[0].field_path == "id");
}

TEST_CASE("PinType: custom domain role is valid for general blueprint plugins",
          "[unit][types][generic-blueprint]") {
    PinType custom;
    custom.id = "community.vendor.CustomPayload";
    custom.schema_id = "community.vendor.custom_payload.v1";
    custom.role = core::DomainRole::kCustom;

    const auto result = validate_pin_type(custom);

    REQUIRE(result.ok());
}

TEST_CASE("PinType: enum text conversion is stable and defensive", "[unit][types]") {
    REQUIRE(to_string(PropagationProductType::kNone) == "none");
    REQUIRE(to_string(PropagationProductType::kArrivalSet) == "arrival_set");
    REQUIRE(to_string(PropagationProductType::kImpulseResponse) == "impulse_response");
    REQUIRE(to_string(PropagationProductType::kPressureField) == "pressure_field");
    REQUIRE(to_string(PropagationProductType::kParticleVelocityField) == "particle_velocity_field");
    REQUIRE(to_string(PropagationProductType::kTransferFunction) == "transfer_function");
    REQUIRE(to_string(PropagationProductType::kTransmissionLossField) == "transmission_loss_field");

    REQUIRE(propagation_product_type_from_string("arrival_set") == PropagationProductType::kArrivalSet);
    REQUIRE(propagation_product_type_from_string("impulse_response") == PropagationProductType::kImpulseResponse);
    REQUIRE(propagation_product_type_from_string("pressure_field") == PropagationProductType::kPressureField);
    REQUIRE(propagation_product_type_from_string("particle_velocity_field") ==
            PropagationProductType::kParticleVelocityField);
    REQUIRE(propagation_product_type_from_string("transfer_function") == PropagationProductType::kTransferFunction);
    REQUIRE(propagation_product_type_from_string("transmission_loss_field") ==
            PropagationProductType::kTransmissionLossField);
    REQUIRE(propagation_product_type_from_string("bogus") == PropagationProductType::kNone);

    REQUIRE(to_string(CoherenceMode::kUnknown) == "unknown");
    REQUIRE(to_string(CoherenceMode::kCoherent) == "coherent");
    REQUIRE(to_string(CoherenceMode::kIncoherent) == "incoherent");
    REQUIRE(to_string(CoherenceMode::kStatistical) == "statistical");

    REQUIRE(coherence_mode_from_string("coherent") == CoherenceMode::kCoherent);
    REQUIRE(coherence_mode_from_string("incoherent") == CoherenceMode::kIncoherent);
    REQUIRE(coherence_mode_from_string("statistical") == CoherenceMode::kStatistical);
    REQUIRE(coherence_mode_from_string("bogus") == CoherenceMode::kUnknown);
}

TEST_CASE("PinType: constraints expose permissive and strict compatibility", "[unit][types]") {
    UnitConstraint source{.unit_id = "Pa", .required = true};
    REQUIRE(source.compatible_with(UnitConstraint{}));
    REQUIRE(source.compatible_with(UnitConstraint{.unit_id = "Pa", .required = true}));
    UnitConstraint any_required;
    any_required.required = true;
    REQUIRE(source.compatible_with(any_required));
    REQUIRE_FALSE(UnitConstraint{}.compatible_with(UnitConstraint{.unit_id = "Pa", .required = true}));
    REQUIRE_FALSE(source.compatible_with(UnitConstraint{.unit_id = "dB", .required = true}));
    REQUIRE(source == UnitConstraint{.unit_id = "Pa", .required = true});
    REQUIRE(source != UnitConstraint{.unit_id = "dB", .required = true});

    SamplingConstraint empty;
    REQUIRE(empty.empty());
    SamplingConstraint source_sampling{.sample_rate_hz = 48000.0, .frame_size = 1024, .time_reference = "utc"};
    REQUIRE_FALSE(source_sampling.empty());
    REQUIRE(source_sampling.compatible_with(SamplingConstraint{}));
    REQUIRE(source_sampling.compatible_with(
        SamplingConstraint{.sample_rate_hz = 48000.0, .frame_size = 1024, .time_reference = "utc"}));
    SamplingConstraint source_without_time;
    source_without_time.sample_rate_hz = 48000.0;
    source_without_time.frame_size = 1024;
    REQUIRE(source_without_time.compatible_with(SamplingConstraint{.time_reference = "tai"}));
    SamplingConstraint mismatched_rate;
    mismatched_rate.sample_rate_hz = 96000.0;
    REQUIRE_FALSE(source_sampling.compatible_with(mismatched_rate));
    SamplingConstraint mismatched_frame;
    mismatched_frame.frame_size = 2048;
    REQUIRE_FALSE(source_sampling.compatible_with(mismatched_frame));
    REQUIRE_FALSE(source_sampling.compatible_with(SamplingConstraint{.time_reference = "gps"}));
    REQUIRE(source_sampling == SamplingConstraint{.sample_rate_hz = 48000.0,
                                                  .frame_size = 1024,
                                                  .time_reference = "utc"});
    REQUIRE(source_sampling != SamplingConstraint{.sample_rate_hz = 96000.0,
                                                  .frame_size = 1024,
                                                  .time_reference = "utc"});
}

TEST_CASE("PinType: equality covers semantic fields", "[unit][types]") {
    auto lhs = impulse_response_type();
    auto rhs = lhs;
    REQUIRE(lhs == rhs);
    rhs.schema_id = "Other";
    REQUIRE(lhs != rhs);
    rhs = lhs;
    rhs.contract_version = 2;
    REQUIRE(lhs != rhs);
    rhs = lhs;
    rhs.required_capabilities = core::Capability::kNone;
    REQUIRE(lhs != rhs);
    rhs = lhs;
    rhs.sampling.frame_size = 42;
    REQUIRE(lhs != rhs);
}

TEST_CASE("PinType: direct compatibility reports all schema and semantic mismatches", "[unit][types]") {
    auto source = array_timeseries_type();
    auto target = array_timeseries_type();
    target.schema_id = "DifferentSchema";
    target.contract_version = 2;
    target.required_capabilities = core::Capability::kImpulseResponse;
    target.coherence = CoherenceMode::kIncoherent;
    source.coherence = CoherenceMode::kCoherent;

    auto result = TypeRelation::check(source, target, context());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 4);
    REQUIRE(result.diagnostics[0].code == "OO-TYPES-REL-001");
    REQUIRE(result.diagnostics[1].code == "OO-TYPES-REL-002");
    REQUIRE(result.diagnostics[2].code == "OO-TYPES-REL-003");
    REQUIRE(result.diagnostics[3].code == "OO-TYPES-REL-007");
    for (const auto& diagnostic : result.diagnostics) {
        REQUIRE(diagnostic.node_id == "downstream");
        REQUIRE(diagnostic.pin_id == "in");
        REQUIRE_FALSE(diagnostic.suggestion.empty());
    }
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

TEST_CASE("TypeRegistry: rejects malformed conversion rules", "[unit][types]") {
    TypeRegistry registry;
    REQUIRE_FALSE(registry.register_conversion(ConversionRule{}));
    ConversionRule missing_from;
    missing_from.id = "missing_from";
    missing_from.to_type_id = "target";
    REQUIRE_FALSE(registry.register_conversion(missing_from));
    ConversionRule ok;
    ok.id = "ok";
    ok.from_type_id = "source";
    ok.to_type_id = "target";
    REQUIRE(registry.register_conversion(ok));
    ConversionRule duplicate;
    duplicate.id = "duplicate";
    duplicate.from_type_id = "source";
    duplicate.to_type_id = "target";
    REQUIRE_FALSE(registry.register_conversion(duplicate));
    REQUIRE(registry.find_conversion("source", "target") != nullptr);
    REQUIRE(registry.find_conversion("target", "source") == nullptr);
    registry.clear();
    REQUIRE(registry.find_conversion("source", "target") == nullptr);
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

TEST_CASE("TypeRegistry: implicit conversion rule allows compatible adapter path", "[unit][types]") {
    TypeRegistry registry;
    REQUIRE(registry.register_type(pressure_field_type()).ok());
    REQUIRE(registry.register_type(impulse_response_type()).ok());
    REQUIRE(registry.register_conversion(ConversionRule{
        .id = "implicit_pressure_to_impulse",
        .from_type_id = "acoustics.PropagationProduct.pressure_field",
        .to_type_id = "acoustics.PropagationProduct.impulse_response",
        .explicit_node_required = false,
        .conversion_node_manifest_id = "SafeImplicitAdapter",
        .suggestion = "",
    }));

    auto result = registry.check_connection("acoustics.PropagationProduct.pressure_field",
                                            "acoustics.PropagationProduct.impulse_response",
                                            context());

    REQUIRE(result.ok());
    REQUIRE_FALSE(result.requires_explicit_conversion);
    REQUIRE(result.diagnostics.empty());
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
