#pragma once
/// @file conversion_rule.hpp
/// @brief Explicit and implicit PinType conversion rules.

#include <string>

namespace openocean {
namespace types {

struct ConversionRule {
    std::string id;
    std::string from_type_id;
    std::string to_type_id;
    bool explicit_node_required = true;
    std::string conversion_node_manifest_id;
    std::string suggestion;

    [[nodiscard]] bool operator==(const ConversionRule& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ConversionRule& rhs) const noexcept {
        return !(*this == rhs);
    }
};

}  // namespace types
}  // namespace openocean
