#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"

namespace openocean::trace {

inline constexpr std::uint32_t kTraceFormatVersion = 1;

enum class TraceChannel : std::uint8_t {
    kRuntime = 0,
    kNode,
    kCache,
    kProcess,
    kArtifact,
    kScheduler,
    kControl,
    kDiagnostic,
    kDebug,
};

enum class TraceImportance : std::uint8_t {
    kTelemetry = 0,
    kAuditCritical,
};

using TraceChannelMask = std::uint32_t;

[[nodiscard]] constexpr TraceChannelMask channel_mask(TraceChannel channel) noexcept {
    return TraceChannelMask{1U} << static_cast<std::uint8_t>(channel);
}

[[nodiscard]] constexpr TraceChannelMask all_channel_mask() noexcept {
    return channel_mask(TraceChannel::kRuntime) | channel_mask(TraceChannel::kNode) |
           channel_mask(TraceChannel::kCache) | channel_mask(TraceChannel::kProcess) |
           channel_mask(TraceChannel::kArtifact) | channel_mask(TraceChannel::kScheduler) |
           channel_mask(TraceChannel::kControl) | channel_mask(TraceChannel::kDiagnostic) |
           channel_mask(TraceChannel::kDebug);
}

[[nodiscard]] std::string_view to_string(TraceChannel channel) noexcept;
[[nodiscard]] std::string_view to_string(TraceImportance importance) noexcept;

struct TraceEvent {
    std::uint64_t sequence = 0;
    std::int64_t monotonic_ns = 0;
    std::uint64_t thread_id = 0;
    TraceChannel channel = TraceChannel::kRuntime;
    TraceImportance importance = TraceImportance::kTelemetry;
    std::string name;
    std::string run_id;
    std::string node_id;
    std::string span_id;
    std::string parent_span_id;
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool operator==(const TraceEvent& rhs) const noexcept = default;
};

struct TraceSessionConfig {
    bool enabled = true;
    TraceChannelMask enabled_channels = all_channel_mask();
    std::size_t max_telemetry_events = 65536;
    std::size_t max_critical_events = 65536;
    std::size_t max_telemetry_bytes = 32U * 1024U * 1024U;
    std::size_t max_critical_bytes = 32U * 1024U * 1024U;
    std::size_t max_attributes_per_event = 32;
    std::size_t max_string_bytes = 4096;
    std::filesystem::path output_path;
};

struct TraceSummary {
    std::uint32_t format_version = kTraceFormatVersion;
    std::uint64_t event_count = 0;
    std::uint64_t critical_event_count = 0;
    std::uint64_t telemetry_event_count = 0;
    std::uint64_t dropped_telemetry_events = 0;
    std::uint64_t filtered_events = 0;
    std::uint64_t rejected_critical_events = 0;
    std::uint64_t file_size_bytes = 0;
    std::string payload_digest;
    std::filesystem::path output_path;

    [[nodiscard]] bool operator==(const TraceSummary& rhs) const noexcept = default;
};

struct TraceArtifact {
    TraceSummary summary;
    std::vector<TraceEvent> events;
};

struct TraceReadLimits {
    std::uint64_t max_file_bytes = 128ULL * 1024ULL * 1024ULL;
    std::uint64_t max_events = 1'000'000ULL;
    std::uint32_t max_event_bytes = 1024U * 1024U;
    std::size_t max_attributes_per_event = 128;
    std::size_t max_string_bytes = 64U * 1024U;
};

struct TraceEventQuery {
    std::uint64_t after_sequence = 0;
    std::size_t limit = 500;
    std::vector<TraceChannel> channels;
    std::string node_id;
    std::string event_name;
};

struct TraceEventPage {
    TraceSummary summary;
    std::vector<TraceEvent> events;
    std::uint64_t next_sequence = 0;
    bool exhausted = true;
};

class TraceRecorder {
public:
    explicit TraceRecorder(TraceSessionConfig config);
    ~TraceRecorder();

    TraceRecorder(const TraceRecorder&) = delete;
    TraceRecorder& operator=(const TraceRecorder&) = delete;
    TraceRecorder(TraceRecorder&&) = delete;
    TraceRecorder& operator=(TraceRecorder&&) = delete;

    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] Status record(TraceEvent event) noexcept;
    [[nodiscard]] Result<TraceSummary> finish() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] Result<TraceArtifact> read_trace_artifact(const std::filesystem::path& path,
                                                        TraceReadLimits limits = {}) noexcept;

[[nodiscard]] Result<TraceEventPage> query_trace_artifact(const TraceArtifact& artifact,
                                                          const TraceEventQuery& query) noexcept;

}  // namespace openocean::trace
