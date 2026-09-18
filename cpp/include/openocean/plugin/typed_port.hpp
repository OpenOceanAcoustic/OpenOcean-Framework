#pragma once

#include <stdexcept>
#include <string>
#include <utility>

namespace openocean::plugin {

enum class SdkPortDirection { kInput, kOutput };

// Declare a stable wire name once in the plugin interface. Consumers pass the
// port object; its payload and direction cannot be substituted by another type.
// This is an authoring descriptor, not a Runtime value or resource handle.
template <class T, SdkPortDirection Direction>
class TypedPort {
public:
    using value_type = T;
    static constexpr SdkPortDirection direction = Direction;

    explicit TypedPort(std::string id, std::string role = {})
        : id_(std::move(id)), role_(std::move(role)) {
        if (id_.empty()) throw std::invalid_argument("SDK port id must not be empty");
    }

    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    [[nodiscard]] const std::string& role() const noexcept { return role_; }

private:
    std::string id_;
    std::string role_;
};

template <class T>
using InputPort = TypedPort<T, SdkPortDirection::kInput>;
template <class T>
using OutputPort = TypedPort<T, SdkPortDirection::kOutput>;

}  // namespace openocean::plugin
