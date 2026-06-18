#pragma once
/// @file type_registry.hpp
/// @brief Registry and relation checker for canonical PinType contracts.

#include "conversion_rule.hpp"
#include "pin_type.hpp"

#include <string_view>
#include <vector>

namespace openocean {
namespace types {

class TypeRegistry {
public:
    [[nodiscard]] TypeCheckResult register_type(PinType type);
    [[nodiscard]] bool register_conversion(ConversionRule rule);

    [[nodiscard]] const PinType* find_type(std::string_view type_id) const noexcept;
    [[nodiscard]] const ConversionRule* find_conversion(std::string_view from_type_id,
                                                        std::string_view to_type_id) const noexcept;
    [[nodiscard]] TypeCheckResult check_connection(std::string_view from_type_id,
                                                   std::string_view to_type_id,
                                                   const TypeCheckContext& context = {}) const;
    [[nodiscard]] std::size_t size() const noexcept { return types_.size(); }
    void clear() noexcept;

private:
    std::vector<PinType> types_;
    std::vector<ConversionRule> conversions_;
};

}  // namespace types
}  // namespace openocean
