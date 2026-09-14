#pragma once

#include <compare>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "openocean/base/result.hpp"

namespace openocean::contracts {
// Required identities are validated at construction/parse. A default value is
// an absent compatibility sentinel, not authorization to access a resource.
template <class Tag>
class Identifier {
public:
    Identifier() = default;
    explicit Identifier(std::string value) : value_(std::move(value)) {
        if (value_.empty() || value_.find('\0') != std::string::npos)
            throw std::invalid_argument("identity must be nonempty and contain no NUL");
    }
    [[nodiscard]] static Result<Identifier> parse(std::string_view text) {
        if (text.empty() || text.find('\0') != std::string_view::npos)
            return Result<Identifier>::Error(ErrorCode::kInvalidArgument,
                                             "identity must be nonempty and contain no NUL");
        return Result<Identifier>::Ok(Identifier(std::string(text)));
    }
    [[nodiscard]] const std::string& value() const noexcept { return value_; }
    [[nodiscard]] bool empty() const noexcept { return value_.empty(); }
    [[nodiscard]] auto operator<=>(const Identifier&) const = default;

private:
    std::string value_;
};

#define OPENOCEAN_DECLARE_ID(Name) \
    struct Name##Tag;              \
    using Name = Identifier<Name##Tag>
OPENOCEAN_DECLARE_ID(SessionId);
OPENOCEAN_DECLARE_ID(RunId);
OPENOCEAN_DECLARE_ID(GraphId);
OPENOCEAN_DECLARE_ID(NodeId);
OPENOCEAN_DECLARE_ID(PinId);
OPENOCEAN_DECLARE_ID(PluginId);
OPENOCEAN_DECLARE_ID(PackageId);
OPENOCEAN_DECLARE_ID(SchemaId);
OPENOCEAN_DECLARE_ID(TypeId);
OPENOCEAN_DECLARE_ID(StateId);
OPENOCEAN_DECLARE_ID(ManifestNodeId);
OPENOCEAN_DECLARE_ID(FrameId);
OPENOCEAN_DECLARE_ID(ActivationId);
OPENOCEAN_DECLARE_ID(MethodId);
OPENOCEAN_DECLARE_ID(OutcomeId);
OPENOCEAN_DECLARE_ID(PluginVersion);
#undef OPENOCEAN_DECLARE_ID
}  // namespace openocean::contracts

namespace std {
template <class Tag>
struct hash<openocean::contracts::Identifier<Tag>> {
    size_t operator()(const openocean::contracts::Identifier<Tag>& id) const noexcept {
        return hash<string>{}(id.value());
    }
};
}  // namespace std
