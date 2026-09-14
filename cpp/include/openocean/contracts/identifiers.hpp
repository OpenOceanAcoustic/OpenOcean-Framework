#pragma once

#include <compare>
#include <functional>
#include <nlohmann/json.hpp>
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
struct PackageVersionKey {
    PackageId package_id{};
    PluginVersion version{};
    [[nodiscard]] static Result<PackageVersionKey> parse(std::string_view id,
                                                         std::string_view ver) {
        auto package = PackageId::parse(id);
        if (!package.ok()) return Result<PackageVersionKey>::Error(package.status());
        auto version = PluginVersion::parse(ver);
        if (!version.ok()) return Result<PackageVersionKey>::Error(version.status());
        return Result<PackageVersionKey>::Ok(
            {std::move(package).value(), std::move(version).value()});
    }
    [[nodiscard]] static Result<PackageVersionKey> parse_legacy(std::string_view text) {
        auto split = text.find('@');
        if (split == text.npos || text.find('@', split + 1) != text.npos)
            return Result<PackageVersionKey>::Error(ErrorCode::kInvalidArgument,
                                                    "ambiguous legacy package key");
        return parse(text.substr(0, split), text.substr(split + 1));
    }
    [[nodiscard]] Result<std::string> legacy_text() const {
        if (package_id.empty() || version.empty() ||
            package_id.value().find('@') != std::string::npos ||
            version.value().find('@') != std::string::npos)
            return Result<std::string>::Error(
                ErrorCode::kInvalidArgument, "package key cannot be represented by legacy catalog");
        return Result<std::string>::Ok(package_id.value() + "@" + version.value());
    }
    [[nodiscard]] nlohmann::json to_json() const {
        return nlohmann::json::array({package_id.value(), version.value()});
    }
    [[nodiscard]] std::string diagnostic() const { return to_json().dump(); }
    [[nodiscard]] auto operator<=>(const PackageVersionKey&) const = default;
};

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
