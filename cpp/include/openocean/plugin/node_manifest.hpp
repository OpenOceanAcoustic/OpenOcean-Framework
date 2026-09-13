#pragma once
/// @file node_manifest.hpp
/// @brief Node declaration contract reused by UI, PinType, and Compiler.

#include <cstdint>
#include <nlohmann/json_fwd.hpp>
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
struct ManifestPortSpec {
    std::string id;
    std::string schema_id;
    std::string schema_version;
    std::string role;
    [[nodiscard]] bool operator==(const ManifestPortSpec&) const = default;
};

void to_json(nlohmann::json& j, const ManifestPortSpec& port);
void from_json(const nlohmann::json& j, ManifestPortSpec& port);

struct NodeManifest {
    std::string id;
    std::string display_name;
    std::vector<std::string> parameter_schemas;
    std::vector<std::string> input_schemas;
    std::vector<std::string> output_schemas;
    std::vector<InputMode> input_modes;
    std::vector<StreamingMode> streaming_modes;
    std::vector<ManifestPortSpec> input_ports{};
    std::vector<ManifestPortSpec> output_ports{};

    [[nodiscard]] bool operator==(const NodeManifest& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const NodeManifest& rhs) const noexcept {
        return !(*this == rhs);
    }
};

void to_json(nlohmann::json& j, const NodeManifest& node);
void from_json(const nlohmann::json& j, NodeManifest& node);

}  // namespace plugin
}  // namespace openocean
