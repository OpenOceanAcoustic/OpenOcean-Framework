#pragma once
/// @file pin.hpp
/// @brief Blueprint pin contract for the user expression graph.

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {
namespace blueprint {

enum class PinDirection : std::uint8_t {
    kInput = 0,
    kOutput,
};

enum class PinKind : std::uint8_t {
    kData = 0,
    kExec,
    kEvent,
};

enum class ExecOutcomeClass : std::uint8_t {
    kNone = 0,
    kSuccess,
    kControl,
    kFailure,
    kCancellation,
};

[[nodiscard]] std::string_view to_string(ExecOutcomeClass value) noexcept;
[[nodiscard]] ExecOutcomeClass exec_outcome_class_from_string(
    std::string_view text) noexcept;

struct ExecPinSemantics {
    std::string outcome_id;
    ExecOutcomeClass outcome_class = ExecOutcomeClass::kNone;
    bool terminal_allowed = false;

    [[nodiscard]] bool empty() const noexcept {
        return outcome_id.empty() && outcome_class == ExecOutcomeClass::kNone &&
               !terminal_allowed;
    }
    [[nodiscard]] bool operator==(const ExecPinSemantics&) const = default;
};

[[nodiscard]] std::string_view to_string(PinDirection direction) noexcept;
[[nodiscard]] PinDirection pin_direction_from_string(std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(PinKind kind) noexcept;
[[nodiscard]] PinKind pin_kind_from_string(std::string_view text) noexcept;

struct Pin {
    std::string id;
    std::string display_name;
    PinDirection direction = PinDirection::kInput;
    PinKind kind = PinKind::kData;
    std::string schema_id;
    std::uint32_t contract_version = 1;
    std::string type_id;
    std::string adapter_id;
    std::string dataset_mapping_id;
    ExecPinSemantics exec{};

    [[nodiscard]] bool operator==(const Pin& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Pin& rhs) const noexcept { return !(*this == rhs); }
};

void to_json(nlohmann::json& j, const Pin& pin);
void from_json(const nlohmann::json& j, Pin& pin);
void to_json(nlohmann::json& j, const ExecPinSemantics& semantics);
void from_json(const nlohmann::json& j, ExecPinSemantics& semantics);

}  // namespace blueprint
}  // namespace openocean
