#pragma once
#include "openocean/contracts/identifiers.hpp"
namespace openocean::contracts {
struct Endpoint {
    NodeId node_id;
    PinId pin_id;
    auto operator<=>(const Endpoint&) const = default;
};
}  // namespace openocean::contracts
