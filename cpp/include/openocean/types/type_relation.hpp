#pragma once
/// @file type_relation.hpp
/// @brief Stateless PinType relation helper.

#include "pin_type.hpp"

namespace openocean {
namespace types {

class TypeRelation {
public:
    [[nodiscard]] static TypeCheckResult check(const PinType& source,
                                               const PinType& target,
                                               const TypeCheckContext& context = {});
};

}  // namespace types
}  // namespace openocean
