#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/status.hpp"

namespace openocean::blueprint {

enum class CallableKind : std::uint8_t { kNone = 0, kPureFunction, kProcedure, kEventHandler };
enum class FunctionParameterDirection : std::uint8_t { kInput = 0, kOutput };
enum class InterfaceMethodKind : std::uint8_t { kFunction = 0, kEvent };
enum class LanguageNodeKind : std::uint8_t {
    kNone = 0,
    kEntry,
    kReturn,
    kCall,
    kInterfaceCall,
    kEventEntry,
    kEventEmit,
    kStateRead,
    kStateWrite
};

[[nodiscard]] std::string_view to_string(CallableKind value) noexcept;
[[nodiscard]] CallableKind callable_kind_from_string(std::string_view value) noexcept;
[[nodiscard]] std::string_view to_string(FunctionParameterDirection value) noexcept;
[[nodiscard]] FunctionParameterDirection function_parameter_direction_from_string(
    std::string_view value) noexcept;
[[nodiscard]] std::string_view to_string(InterfaceMethodKind value) noexcept;
[[nodiscard]] InterfaceMethodKind interface_method_kind_from_string(
    std::string_view value) noexcept;
[[nodiscard]] std::string_view to_string(LanguageNodeKind value) noexcept;
[[nodiscard]] LanguageNodeKind language_node_kind_from_string(std::string_view value) noexcept;

struct FunctionParameter {
    std::string id;
    FunctionParameterDirection direction = FunctionParameterDirection::kInput;
    std::string schema_id;
    std::string type_id;
    bool required = false;
    std::optional<nlohmann::json> default_value;
    [[nodiscard]] bool operator==(const FunctionParameter&) const = default;
};

struct FunctionSignature {
    CallableKind kind = CallableKind::kNone;
    std::string signature_id;
    std::uint32_t version = 1;
    std::vector<FunctionParameter> parameters;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] Status validate() const;
    [[nodiscard]] bool operator==(const FunctionSignature&) const = default;
};

struct StateCellSpec {
    std::string id;
    std::string schema_id;
    std::string type_id;
    nlohmann::json default_value;
    std::size_t max_bytes = 1024U * 1024U;
    [[nodiscard]] bool operator==(const StateCellSpec&) const = default;
};

struct InterfaceMethodSpec {
    std::string method_id;
    InterfaceMethodKind kind = InterfaceMethodKind::kFunction;
    FunctionSignature signature;
    [[nodiscard]] bool operator==(const InterfaceMethodSpec&) const = default;
};

struct InterfaceBindingSpec {
    std::string interface_asset_id;
    std::string method_id;
    std::string implementation_asset_id;
    [[nodiscard]] bool operator==(const InterfaceBindingSpec&) const = default;
};

struct BlueprintLanguageContract {
    FunctionSignature callable;
    std::vector<StateCellSpec> state_cells;
    std::vector<InterfaceMethodSpec> interface_methods;
    std::vector<InterfaceBindingSpec> interface_bindings;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] Status validate(std::string_view asset_type) const;
    [[nodiscard]] bool operator==(const BlueprintLanguageContract&) const = default;
};

struct LanguageNodeSpec {
    LanguageNodeKind kind = LanguageNodeKind::kNone;
    std::string target_asset_id;
    std::string interface_asset_id;
    std::string method_id;
    std::string state_id;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool operator==(const LanguageNodeSpec&) const = default;
};

void to_json(nlohmann::json&, const FunctionParameter&);
void from_json(const nlohmann::json&, FunctionParameter&);
void to_json(nlohmann::json&, const FunctionSignature&);
void from_json(const nlohmann::json&, FunctionSignature&);
void to_json(nlohmann::json&, const StateCellSpec&);
void from_json(const nlohmann::json&, StateCellSpec&);
void to_json(nlohmann::json&, const InterfaceMethodSpec&);
void from_json(const nlohmann::json&, InterfaceMethodSpec&);
void to_json(nlohmann::json&, const InterfaceBindingSpec&);
void from_json(const nlohmann::json&, InterfaceBindingSpec&);
void to_json(nlohmann::json&, const BlueprintLanguageContract&);
void from_json(const nlohmann::json&, BlueprintLanguageContract&);
void to_json(nlohmann::json&, const LanguageNodeSpec&);
void from_json(const nlohmann::json&, LanguageNodeSpec&);

}  // namespace openocean::blueprint
