#include "openocean/plugin/node_manifest.hpp"

#include <algorithm>

namespace openocean {
namespace plugin {

std::string_view to_string(InputMode mode) noexcept {
    switch (mode) {
        case InputMode::kMemory:
            return "memory";
        case InputMode::kOfflineFile:
            return "offline_file";
        case InputMode::kLiveStream:
            return "live_stream";
        case InputMode::kReplay:
            return "replay";
        case InputMode::kGenerated:
            return "generated";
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
        case StreamingMode::kNone:
            return "none";
        case StreamingMode::kInput:
            return "input";
        case StreamingMode::kOutput:
            return "output";
        case StreamingMode::kBidirectional:
            return "bidirectional";
    }
    return "none";
}

StreamingMode streaming_mode_from_string(std::string_view text) noexcept {
    if (text == "input") return StreamingMode::kInput;
    if (text == "output") return StreamingMode::kOutput;
    if (text == "bidirectional") return StreamingMode::kBidirectional;
    return StreamingMode::kNone;
}

bool NodeManifest::operator==(const NodeManifest& rhs) const noexcept {
    return id == rhs.id && display_name == rhs.display_name &&
           parameter_schemas == rhs.parameter_schemas && input_schemas == rhs.input_schemas &&
           output_schemas == rhs.output_schemas && input_modes == rhs.input_modes &&
           streaming_modes == rhs.streaming_modes && input_ports == rhs.input_ports &&
           output_ports == rhs.output_ports;
}

}  // namespace plugin
}  // namespace openocean
