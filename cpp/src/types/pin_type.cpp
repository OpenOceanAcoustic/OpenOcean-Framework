#include "openocean/types/type_registry.hpp"
#include "openocean/types/type_relation.hpp"

#include <algorithm>
#include <utility>

namespace openocean {
namespace types {

namespace {

[[nodiscard]] bool all_capabilities_present(core::Capability provided,
                                            core::Capability required) noexcept {
    return (static_cast<std::uint32_t>(provided) & static_cast<std::uint32_t>(required)) ==
           static_cast<std::uint32_t>(required);
}

[[nodiscard]] bool has_any_capability(core::Capability capabilities) noexcept {
    return capabilities != core::Capability::kNone;
}

void add_type_error(TypeCheckResult& result,
                    std::string code,
                    std::string message,
                    std::string field_path,
                    std::string suggestion = {}) {
    diagnostics::Diagnostic diag = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diag.field_path = std::move(field_path);
    diag.suggestion = std::move(suggestion);
    result.compatible = false;
    result.diagnostics.push_back(std::move(diag));
}

}  // namespace

std::string_view to_string(PropagationProductType type) noexcept {
    switch (type) {
        case PropagationProductType::kNone: return "none";
        case PropagationProductType::kArrivalSet: return "arrival_set";
        case PropagationProductType::kImpulseResponse: return "impulse_response";
        case PropagationProductType::kPressureField: return "pressure_field";
        case PropagationProductType::kParticleVelocityField: return "particle_velocity_field";
        case PropagationProductType::kTransferFunction: return "transfer_function";
        case PropagationProductType::kTransmissionLossField: return "transmission_loss_field";
    }
    return "none";
}

PropagationProductType propagation_product_type_from_string(std::string_view text) noexcept {
    if (text == "arrival_set") return PropagationProductType::kArrivalSet;
    if (text == "impulse_response") return PropagationProductType::kImpulseResponse;
    if (text == "pressure_field") return PropagationProductType::kPressureField;
    if (text == "particle_velocity_field") return PropagationProductType::kParticleVelocityField;
    if (text == "transfer_function") return PropagationProductType::kTransferFunction;
    if (text == "transmission_loss_field") return PropagationProductType::kTransmissionLossField;
    return PropagationProductType::kNone;
}

std::string_view to_string(CoherenceMode mode) noexcept {
    switch (mode) {
        case CoherenceMode::kUnknown: return "unknown";
        case CoherenceMode::kCoherent: return "coherent";
        case CoherenceMode::kIncoherent: return "incoherent";
        case CoherenceMode::kStatistical: return "statistical";
    }
    return "unknown";
}

CoherenceMode coherence_mode_from_string(std::string_view text) noexcept {
    if (text == "coherent") return CoherenceMode::kCoherent;
    if (text == "incoherent") return CoherenceMode::kIncoherent;
    if (text == "statistical") return CoherenceMode::kStatistical;
    return CoherenceMode::kUnknown;
}

bool UnitConstraint::compatible_with(const UnitConstraint& target) const noexcept {
    if (!target.required && target.unit_id.empty()) return true;
    if (target.required && unit_id.empty()) return false;
    if (unit_id.empty() || target.unit_id.empty()) return true;
    return unit_id == target.unit_id;
}

bool UnitConstraint::operator==(const UnitConstraint& rhs) const noexcept {
    return unit_id == rhs.unit_id && required == rhs.required;
}

bool SamplingConstraint::empty() const noexcept {
    return sample_rate_hz == 0.0 && frame_size == 0 && time_reference.empty();
}

bool SamplingConstraint::compatible_with(const SamplingConstraint& target) const noexcept {
    if (target.sample_rate_hz > 0.0 && sample_rate_hz != target.sample_rate_hz) return false;
    if (target.frame_size > 0 && frame_size != target.frame_size) return false;
    if (!target.time_reference.empty() && !time_reference.empty() &&
        time_reference != target.time_reference) {
        return false;
    }
    return true;
}

bool SamplingConstraint::operator==(const SamplingConstraint& rhs) const noexcept {
    return sample_rate_hz == rhs.sample_rate_hz &&
           frame_size == rhs.frame_size &&
           time_reference == rhs.time_reference;
}

bool PinType::operator==(const PinType& rhs) const noexcept {
    return id == rhs.id &&
           schema_id == rhs.schema_id &&
           contract_version == rhs.contract_version &&
           role == rhs.role &&
           propagation_product == rhs.propagation_product &&
           provided_capabilities == rhs.provided_capabilities &&
           required_capabilities == rhs.required_capabilities &&
           signal_domain == rhs.signal_domain &&
           has_signal_domain == rhs.has_signal_domain &&
           coherence == rhs.coherence &&
           unit == rhs.unit &&
           coordinate_frame == rhs.coordinate_frame &&
           sampling == rhs.sampling;
}

bool TypeCheckResult::ok() const noexcept {
    return compatible && diagnostics.empty();
}

void TypeCheckResult::add_error(std::string code,
                                std::string message,
                                const TypeCheckContext& context,
                                std::string field_path,
                                std::string suggestion) {
    auto diag = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diag.node_id = context.to_node_id.empty() ? context.from_node_id : context.to_node_id;
    diag.pin_id = context.to_pin_id.empty() ? context.from_pin_id : context.to_pin_id;
    diag.field_path = std::move(field_path);
    diag.suggestion = std::move(suggestion);
    compatible = false;
    diagnostics.push_back(std::move(diag));
}

TypeCheckResult validate_pin_type(const PinType& type) {
    TypeCheckResult result;
    if (type.id.empty()) {
        add_type_error(result, "OO-TYPES-001", "pin type id is required", "id",
                       "Use a stable canonical type id such as acoustics.PropagationProduct.impulse_response.");
    }
    if (type.schema_id.empty()) {
        add_type_error(result, "OO-TYPES-002", "schema_id is required", "schema_id",
                       "PinType must reference a canonical Schema contract.");
    }
    if (type.contract_version == 0) {
        add_type_error(result, "OO-TYPES-003", "contract_version must be greater than zero",
                       "contract_version", "Use the schema contract version declared by M02.");
    }
    if (type.role == core::DomainRole::kCustom) {
        add_type_error(result, "OO-TYPES-004", "pin role is unknown or custom", "role",
                       "Use a canonical DomainRole from core::BuiltinRegistry.");
    }
    if (type.unit.required && type.unit.unit_id.empty()) {
        add_type_error(result, "OO-TYPES-005", "required unit constraint has no unit_id",
                       "unit.unit_id", "Set the canonical unit id or mark the unit as optional.");
    }
    return result;
}

TypeCheckResult check_pin_type_compatibility(const PinType& source,
                                             const PinType& target,
                                             const TypeCheckContext& context) {
    TypeCheckResult result;

    auto source_validation = validate_pin_type(source);
    if (!source_validation.ok()) {
        result.compatible = false;
        for (auto diag : source_validation.diagnostics) {
            diag.node_id = context.from_node_id;
            diag.pin_id = context.from_pin_id;
            result.diagnostics.push_back(std::move(diag));
        }
    }
    auto target_validation = validate_pin_type(target);
    if (!target_validation.ok()) {
        result.compatible = false;
        for (auto diag : target_validation.diagnostics) {
            diag.node_id = context.to_node_id;
            diag.pin_id = context.to_pin_id;
            result.diagnostics.push_back(std::move(diag));
        }
    }
    if (!source_validation.ok() || !target_validation.ok()) return result;

    if (source.schema_id != target.schema_id) {
        result.add_error("OO-TYPES-REL-001",
                         "schema_id mismatch: " + source.schema_id + " -> " + target.schema_id,
                         context, "schema_id",
                         "Insert an explicit conversion node or register a safe conversion rule.");
    }
    if (source.contract_version != target.contract_version) {
        result.add_error("OO-TYPES-REL-002",
                         "contract_version mismatch",
                         context, "contract_version",
                         "Use compatible schema versions or add a version adapter.");
    }
    if (has_any_capability(target.required_capabilities) &&
        !all_capabilities_present(source.provided_capabilities, target.required_capabilities)) {
        result.add_error("OO-TYPES-REL-003",
                         "required capability is not provided by upstream pin",
                         context, "required_capabilities",
                         "Connect a provider with the required capability or insert a conversion node.");
    }
    if (source.has_signal_domain && target.has_signal_domain &&
        source.signal_domain != target.signal_domain) {
        result.add_error("OO-TYPES-REL-004",
                         "signal domain mismatch",
                         context, "signal_domain",
                         "Insert a domain conversion node or connect matching signal domains.");
    }
    if (!source.unit.compatible_with(target.unit)) {
        result.add_error("OO-TYPES-REL-005",
                         "unit constraint mismatch",
                         context, "unit",
                         "Insert a unit conversion node or connect matching units.");
    }
    if (!source.coordinate_frame.empty() && !target.coordinate_frame.empty() &&
        source.coordinate_frame != target.coordinate_frame) {
        result.add_error("OO-TYPES-REL-006",
                         "coordinate frame mismatch",
                         context, "coordinate_frame",
                         "Insert a coordinate transform node.");
    }
    if (source.coherence != CoherenceMode::kUnknown &&
        target.coherence != CoherenceMode::kUnknown &&
        source.coherence != target.coherence) {
        result.add_error("OO-TYPES-REL-007",
                         "coherence mode mismatch",
                         context, "coherence",
                         "Use a synthesis method compatible with the upstream coherence mode.");
    }
    if (!source.sampling.compatible_with(target.sampling)) {
        result.add_error("OO-TYPES-REL-008",
                         "sampling constraint mismatch",
                         context, "sampling",
                         "Resample or frame the signal before connecting it.");
    }

    return result;
}

bool ConversionRule::operator==(const ConversionRule& rhs) const noexcept {
    return id == rhs.id &&
           from_type_id == rhs.from_type_id &&
           to_type_id == rhs.to_type_id &&
           explicit_node_required == rhs.explicit_node_required &&
           conversion_node_manifest_id == rhs.conversion_node_manifest_id &&
           suggestion == rhs.suggestion;
}

TypeCheckResult TypeRegistry::register_type(PinType type) {
    auto validation = validate_pin_type(type);
    if (!validation.ok()) return validation;
    if (find_type(type.id) != nullptr) {
        TypeCheckResult result;
        add_type_error(result, "OO-TYPES-REG-001", "duplicate pin type id: " + type.id,
                       "id", "PinType ids must be unique inside a TypeRegistry.");
        return result;
    }
    types_.push_back(std::move(type));
    return validation;
}

bool TypeRegistry::register_conversion(ConversionRule rule) {
    if (rule.id.empty() || rule.from_type_id.empty() || rule.to_type_id.empty()) return false;
    if (find_conversion(rule.from_type_id, rule.to_type_id) != nullptr) return false;
    conversions_.push_back(std::move(rule));
    return true;
}

const PinType* TypeRegistry::find_type(std::string_view type_id) const noexcept {
    auto it = std::find_if(types_.begin(), types_.end(), [&](const PinType& type) {
        return type.id == type_id;
    });
    return it == types_.end() ? nullptr : &(*it);
}

const ConversionRule* TypeRegistry::find_conversion(std::string_view from_type_id,
                                                    std::string_view to_type_id) const noexcept {
    auto it = std::find_if(conversions_.begin(), conversions_.end(), [&](const ConversionRule& rule) {
        return rule.from_type_id == from_type_id && rule.to_type_id == to_type_id;
    });
    return it == conversions_.end() ? nullptr : &(*it);
}

TypeCheckResult TypeRegistry::check_connection(std::string_view from_type_id,
                                               std::string_view to_type_id,
                                               const TypeCheckContext& context) const {
    TypeCheckResult result;
    const auto* source = find_type(from_type_id);
    const auto* target = find_type(to_type_id);
    if (source == nullptr) {
        result.add_error("OO-TYPES-REG-002", "source pin type is not registered",
                         context, "from_type_id",
                         "Register the source PinType before checking graph connections.");
    }
    if (target == nullptr) {
        result.add_error("OO-TYPES-REG-003", "target pin type is not registered",
                         context, "to_type_id",
                         "Register the target PinType before checking graph connections.");
    }
    if (source == nullptr || target == nullptr) return result;

    auto direct = check_pin_type_compatibility(*source, *target, context);
    if (direct.ok()) return direct;

    if (const auto* conversion = find_conversion(from_type_id, to_type_id)) {
        TypeCheckResult converted;
        converted.compatible = !conversion->explicit_node_required;
        converted.requires_explicit_conversion = conversion->explicit_node_required;
        if (conversion->explicit_node_required) {
            converted.add_error("OO-TYPES-REL-009",
                                "connection requires an explicit conversion node",
                                context, "conversion",
                                conversion->suggestion.empty()
                                    ? "Insert conversion node: " + conversion->conversion_node_manifest_id
                                    : conversion->suggestion);
        }
        return converted;
    }

    return direct;
}

void TypeRegistry::clear() noexcept {
    types_.clear();
    conversions_.clear();
}

TypeCheckResult TypeRelation::check(const PinType& source,
                                    const PinType& target,
                                    const TypeCheckContext& context) {
    return check_pin_type_compatibility(source, target, context);
}

}  // namespace types
}  // namespace openocean
