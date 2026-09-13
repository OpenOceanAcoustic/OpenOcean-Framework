#pragma once
#include <span>
#include <string>

#include "openocean/trace/trace_recorder.hpp"
namespace openocean::trace::detail {
Status validate_event(const TraceEvent& event, std::size_t max_attributes,
                      std::size_t max_string_bytes);
std::size_t estimated_event_bytes(const TraceEvent& event) noexcept;
struct EncodedTrace {
    std::string bytes;
    TraceSummary summary;
};
Result<EncodedTrace> encode_trace(std::span<const TraceEvent> events, TraceSummary summary,
                                  std::size_t reserve_bytes);
Result<TraceArtifact> decode_trace(std::string_view bytes, const std::filesystem::path& path,
                                   TraceReadLimits limits);
}  // namespace openocean::trace::detail
