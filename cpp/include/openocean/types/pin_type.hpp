#pragma once
/// @file pin_type.hpp
/// @brief Canonical PinType contract for M04 pre-compile validation.

#include "openocean/diagnostics/diagnostic.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace types {

struct UnitConstraint {
    std::string unit_id;
    bool required = false;

    [[nodiscard]] bool compatible_with(const UnitConstraint& target) const noexcept;
    [[nodiscard]] bool operator==(const UnitConstraint& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const UnitConstraint& rhs) const noexcept { return !(*this == rhs); }
};

struct SamplingConstraint {
    double sample_rate_hz = 0.0;
    std::uint32_t frame_size = 0;
    std::string time_reference;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool compatible_with(const SamplingConstraint& target) const noexcept;
    [[nodiscard]] bool operator==(const SamplingConstraint& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const SamplingConstraint& rhs) const noexcept { return !(*this == rhs); }
};

struct PinType {
    std::string id;
    std::string schema_id;
    std::uint32_t contract_version = 1;
    UnitConstraint unit;
    std::string coordinate_frame;
    SamplingConstraint sampling;

    [[nodiscard]] bool operator==(const PinType& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PinType& rhs) const noexcept { return !(*this == rhs); }
};

struct TypeCheckContext {
    std::string from_node_id;
    std::string from_pin_id;
    std::string to_node_id;
    std::string to_pin_id;
    std::string adapter_id;
};

struct TypeCheckResult {
    bool compatible = true;
    bool requires_explicit_conversion = false;
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept;
    void add_error(std::string code,
                   std::string message,
                   const TypeCheckContext& context,
                   std::string field_path,
                   std::string suggestion = {});
};

[[nodiscard]] TypeCheckResult validate_pin_type(const PinType& type);
[[nodiscard]] TypeCheckResult check_pin_type_compatibility(const PinType& source,
                                                           const PinType& target,
                                                           const TypeCheckContext& context = {});

}  // namespace types
}  // namespace openocean
