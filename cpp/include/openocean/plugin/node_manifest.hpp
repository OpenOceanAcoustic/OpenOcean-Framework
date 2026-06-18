#pragma once
/// @file node_manifest.hpp
/// @brief Node declaration contract reused by UI, PinType, and Compiler.

#include "openocean/core/registry/builtin_registry.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace plugin {

enum class InputMode : std::uint8_t {
    kMemory = 0,
    kOfflineFile,
    kLiveStream,
    kReplay,
    kGenerated,
};

enum class StreamingMode : std::uint8_t {
    kNone = 0,
    kInput,
    kOutput,
    kBidirectional,
};

[[nodiscard]] std::string_view to_string(InputMode mode) noexcept;
[[nodiscard]] InputMode input_mode_from_string(std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(StreamingMode mode) noexcept;
[[nodiscard]] StreamingMode streaming_mode_from_string(std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(core::DomainRole role) noexcept;
[[nodiscard]] std::string_view to_string(core::Capability capability) noexcept;

struct PhysicalAssumption {
    std::string dimension;
    std::string domain;
    std::string coherence;
    std::string geometry;
    std::string boundary_model;
    double min_frequency_hz = 0.0;
    double max_frequency_hz = 0.0;
    double max_range_m = 0.0;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool operator==(const PhysicalAssumption& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PhysicalAssumption& rhs) const noexcept { return !(*this == rhs); }
};

struct NodeManifest {
    std::string id;
    std::string display_name;
    core::DomainRole domain_role = core::DomainRole::kCustom;
    std::vector<std::string> parameter_schemas;
    std::vector<std::string> input_schemas;
    std::vector<std::string> output_schemas;
    core::Capability provided_capabilities = core::Capability::kNone;
    core::Capability required_capabilities = core::Capability::kNone;
    std::vector<std::string> unknown_capabilities;
    std::vector<InputMode> input_modes;
    std::vector<StreamingMode> streaming_modes;
    PhysicalAssumption physical_assumption;

    [[nodiscard]] bool provides(core::Capability capability) const noexcept;
    [[nodiscard]] bool requires_capability(core::Capability capability) const noexcept;
    [[nodiscard]] bool operator==(const NodeManifest& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const NodeManifest& rhs) const noexcept { return !(*this == rhs); }
};

[[nodiscard]] core::Capability capability_from_string(std::string_view text) noexcept;
[[nodiscard]] std::vector<std::string> capability_names(core::Capability capabilities);

void to_json(nlohmann::json& j, const PhysicalAssumption& assumption);
void from_json(const nlohmann::json& j, PhysicalAssumption& assumption);
void to_json(nlohmann::json& j, const NodeManifest& node);
void from_json(const nlohmann::json& j, NodeManifest& node);

}  // namespace plugin
}  // namespace openocean
