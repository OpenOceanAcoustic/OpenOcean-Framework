#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contract_validation.hpp"
#include "openocean/base/result.hpp"
#include "openocean/core/field_path.hpp"

namespace openocean::contracts {

enum class PayloadValueType {
    kUnknown = 0,
    kString,
    kFloat64,
    kInt64,
    kBool,
    kJson,
    kArrayFloat64,
    kTensorFloat64,
    kArtifactRef,
};

[[nodiscard]] std::string_view to_string(PayloadValueType type) noexcept;
[[nodiscard]] PayloadValueType payload_value_type_from_string(std::string_view text) noexcept;

struct FieldSchema {
    std::string id;
    PayloadValueType type = PayloadValueType::kUnknown;
    bool required = false;
    std::string default_value;
    std::string unit;
    std::optional<double> min;
    std::optional<double> max;
    std::vector<std::string> enum_values;
    std::vector<int> shape;
    std::vector<std::string> semantic_tags;
    std::string description;
    std::optional<core::FieldPath> path{};

    std::optional<nlohmann::json> default_value_object{};
    [[nodiscard]] Result<std::optional<nlohmann::json>> resolved_default() const;
    [[nodiscard]] bool operator==(const FieldSchema& rhs) const;
    [[nodiscard]] bool operator!=(const FieldSchema& rhs) const noexcept { return !(*this == rhs); }
};

struct PayloadSchema {
    std::string schema_id;
    std::string schema_version;
    std::string description;
    std::vector<FieldSchema> fields;
    std::vector<std::string> contract_package_closure{};

    [[nodiscard]] const FieldSchema* field(std::string_view id) const noexcept;
    [[nodiscard]] const FieldSchema* field(const core::FieldPath& path) const;
    [[nodiscard]] ContractValidationResult validate() const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<PayloadSchema> from_json_object(
        const nlohmann::json& value) noexcept;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Result<PayloadSchema> from_json(std::string_view json_text) noexcept;

    [[nodiscard]] bool operator==(const PayloadSchema& rhs) const;
    [[nodiscard]] bool operator!=(const PayloadSchema& rhs) const noexcept {
        return !(*this == rhs);
    }
};

}  // namespace openocean::contracts
