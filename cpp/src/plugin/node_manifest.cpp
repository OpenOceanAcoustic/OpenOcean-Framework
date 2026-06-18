#include "openocean/plugin/node_manifest.hpp"

#include <algorithm>

namespace openocean {
namespace plugin {

namespace {

std::string_view strip_capability_prefix(std::string_view text) noexcept {
    constexpr std::string_view provides = "provides.";
    if (text.rfind(provides, 0) == 0) return text.substr(provides.size());
    return text;
}

}  // namespace

std::string_view to_string(InputMode mode) noexcept {
    switch (mode) {
        case InputMode::kMemory: return "memory";
        case InputMode::kOfflineFile: return "offline_file";
        case InputMode::kLiveStream: return "live_stream";
        case InputMode::kReplay: return "replay";
        case InputMode::kGenerated: return "generated";
    }
    return "memory";
}

InputMode input_mode_from_string(std::string_view text) noexcept {
    if (text == "offline_file") return InputMode::kOfflineFile;
    if (text == "live_stream") return InputMode::kLiveStream;
    if (text == "replay") return InputMode::kReplay;
    if (text == "generated") return InputMode::kGenerated;
    return InputMode::kMemory;
}

std::string_view to_string(StreamingMode mode) noexcept {
    switch (mode) {
        case StreamingMode::kNone: return "none";
        case StreamingMode::kInput: return "input";
        case StreamingMode::kOutput: return "output";
        case StreamingMode::kBidirectional: return "bidirectional";
    }
    return "none";
}

StreamingMode streaming_mode_from_string(std::string_view text) noexcept {
    if (text == "input") return StreamingMode::kInput;
    if (text == "output") return StreamingMode::kOutput;
    if (text == "bidirectional") return StreamingMode::kBidirectional;
    return StreamingMode::kNone;
}

std::string_view to_string(core::DomainRole role) noexcept {
    auto& reg = core::BuiltinRegistry::domain_roles();
    if (auto* entry = reg.find(static_cast<std::uint32_t>(role))) return entry->name;
    return "Custom";
}

std::string_view to_string(core::Capability capability) noexcept {
    auto& reg = core::BuiltinRegistry::capabilities();
    for (const auto& entry : reg.all()) {
        const auto flag = static_cast<core::Capability>(1U << entry.id);
        if (flag == capability) return entry.name;
    }
    return "none";
}

bool PhysicalAssumption::empty() const noexcept {
    return dimension.empty() &&
           domain.empty() &&
           coherence.empty() &&
           geometry.empty() &&
           boundary_model.empty() &&
           min_frequency_hz == 0.0 &&
           max_frequency_hz == 0.0 &&
           max_range_m == 0.0;
}

bool PhysicalAssumption::operator==(const PhysicalAssumption& rhs) const noexcept {
    return dimension == rhs.dimension &&
           domain == rhs.domain &&
           coherence == rhs.coherence &&
           geometry == rhs.geometry &&
           boundary_model == rhs.boundary_model &&
           min_frequency_hz == rhs.min_frequency_hz &&
           max_frequency_hz == rhs.max_frequency_hz &&
           max_range_m == rhs.max_range_m;
}

bool NodeManifest::provides(core::Capability capability) const noexcept {
    return core::has_capability(provided_capabilities, capability);
}

bool NodeManifest::requires_capability(core::Capability capability) const noexcept {
    return core::has_capability(required_capabilities, capability);
}

bool NodeManifest::operator==(const NodeManifest& rhs) const noexcept {
    return id == rhs.id &&
           display_name == rhs.display_name &&
           domain_role == rhs.domain_role &&
           parameter_schemas == rhs.parameter_schemas &&
           input_schemas == rhs.input_schemas &&
           output_schemas == rhs.output_schemas &&
           provided_capabilities == rhs.provided_capabilities &&
           required_capabilities == rhs.required_capabilities &&
           unknown_capabilities == rhs.unknown_capabilities &&
           input_modes == rhs.input_modes &&
           streaming_modes == rhs.streaming_modes &&
           physical_assumption == rhs.physical_assumption;
}

core::Capability capability_from_string(std::string_view text) noexcept {
    text = strip_capability_prefix(text);
    auto& reg = core::BuiltinRegistry::capabilities();
    if (auto* entry = reg.find(text)) {
        return static_cast<core::Capability>(1U << entry->id);
    }
    return core::Capability::kNone;
}

std::vector<std::string> capability_names(core::Capability capabilities) {
    std::vector<std::string> names;
    auto& reg = core::BuiltinRegistry::capabilities();
    for (const auto& entry : reg.all()) {
        const auto flag = static_cast<core::Capability>(1U << entry.id);
        if (core::has_capability(capabilities, flag)) names.emplace_back(entry.name);
    }
    return names;
}

}  // namespace plugin
}  // namespace openocean
