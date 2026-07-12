#pragma once

#include "openocean/base/result.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace openocean::project {

using AssetIdStringGenerator = std::function<Result<std::string>()>;

class AssetId {
public:
    AssetId() = default;

    [[nodiscard]] static Result<AssetId> parse(std::string_view value);
    [[nodiscard]] static Result<AssetId> generate(
        const AssetIdStringGenerator& generator = {});

    [[nodiscard]] const std::string& value() const noexcept { return value_; }
    [[nodiscard]] bool empty() const noexcept { return value_.empty(); }

    [[nodiscard]] bool operator==(const AssetId&) const noexcept = default;
    [[nodiscard]] bool operator<(const AssetId& rhs) const noexcept {
        return value_ < rhs.value_;
    }

private:
    explicit AssetId(std::string value) : value_(std::move(value)) {}
    std::string value_;
};

}  // namespace openocean::project
