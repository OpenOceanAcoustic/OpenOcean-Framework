#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contract_validation.hpp"
#include "openocean/base/result.hpp"
#include "openocean/core/field_path.hpp"
#include "payload_schema.hpp"

namespace openocean::contracts {

enum class BindingSourceType {
    kUnknown = 0,
    kUpstreamField,
    kFixedValue,
    kGraphParam,
    kRuntimeParam,
    kAdapterOutput,
};

[[nodiscard]] std::string_view to_string(BindingSourceType type) noexcept;
[[nodiscard]] BindingSourceType binding_source_type_from_string(std::string_view text) noexcept;

struct BindingSource {
    BindingSourceType type = BindingSourceType::kUnknown;
    std::string node_id;
    std::string field_path;
    std::string value;
    std::string parameter_name;
    std::optional<core::FieldPath> path{};
    std::optional<nlohmann::json> literal{};

    [[nodiscard]] static BindingSource upstream_field(std::string node_id, std::string field_path);
    [[nodiscard]] static BindingSource fixed_value(std::string value);
    [[nodiscard]] static BindingSource fixed_value_object(nlohmann::json value);
    [[nodiscard]] static BindingSource graph_param(std::string name);
    [[nodiscard]] static BindingSource runtime_param(std::string name);
    [[nodiscard]] static BindingSource adapter_output(std::string field_path);

    [[nodiscard]] bool operator==(const BindingSource& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const BindingSource& rhs) const noexcept {
        return !(*this == rhs);
    }
};

enum class MappingOperationKind {
    kUnknown = 0,
    kRename,
    kSelect,
    kSlice,
    kReshape,
    kUnitConvert,
    kScale,
    kOffset,
    kDefaultValue,
    kMerge,
    kSplit,
};

[[nodiscard]] std::string_view to_string(MappingOperationKind kind) noexcept;
[[nodiscard]] MappingOperationKind mapping_operation_kind_from_string(
    std::string_view text) noexcept;
[[nodiscard]] bool is_supported_declarative_mapping_operation(MappingOperationKind kind) noexcept;
[[nodiscard]] bool is_deferred_mapping_operation(MappingOperationKind kind) noexcept;
[[nodiscard]] bool mapping_operation_requires_argument(MappingOperationKind kind) noexcept;

struct MappingOperation {
    MappingOperationKind kind = MappingOperationKind::kUnknown;
    std::string argument;
    std::optional<core::FieldPath> path{};
    std::optional<nlohmann::json> argument_value{};

    [[nodiscard]] bool operator==(const MappingOperation& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const MappingOperation& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct MappingExpression {
    std::vector<MappingOperation> operations;

    [[nodiscard]] ContractValidationResult validate() const;
    [[nodiscard]] bool operator==(const MappingExpression& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const MappingExpression& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct FieldBinding {
    std::string target_field;
    BindingSource source;
    MappingExpression mapping;
    std::optional<core::FieldPath> target_path{};

    [[nodiscard]] ContractValidationResult validate(const PayloadSchema& target_schema) const;
    [[nodiscard]] std::map<std::string, std::string> to_snapshot_attributes(
        std::string_view prefix) const;
    [[nodiscard]] nlohmann::json to_json_value() const;
    [[nodiscard]] static Result<FieldBinding> from_json_value(const nlohmann::json&) noexcept;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Result<FieldBinding> from_json(std::string_view json_text) noexcept;

    [[nodiscard]] bool operator==(const FieldBinding& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const FieldBinding& rhs) const noexcept {
        return !(*this == rhs);
    }
};

// Preparation boundary: resolves legacy text once; execution accepts prepared paths only.
[[nodiscard]] Status prepare_binding_paths(FieldBinding& binding,
                                           const PayloadSchema* source_schema = nullptr,
                                           const PayloadSchema* target_schema = nullptr);
}  // namespace openocean::contracts
