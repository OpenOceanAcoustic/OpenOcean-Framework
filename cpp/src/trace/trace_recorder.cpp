#include "openocean/trace/trace_recorder.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>


#include "trace_codec.hpp"
#include "trace_storage.hpp"
namespace openocean::trace {
using detail::validate_event;
using detail::estimated_event_bytes;
struct TraceRecorder::Impl {
    explicit Impl(TraceSessionConfig value) : config(std::move(value)) {}

    TraceSessionConfig config;
    mutable std::mutex mutex;
    std::vector<TraceEvent> events;
    std::uint64_t next_sequence = 1;
    std::uint64_t critical_count = 0;
    std::uint64_t telemetry_count = 0;
    std::uint64_t dropped_telemetry = 0;
    std::uint64_t filtered = 0;
    std::uint64_t rejected_critical = 0;
    std::size_t telemetry_bytes = 0;
    std::size_t critical_bytes = 0;
    bool finished = false;
    TraceSummary final_summary;
};

std::string_view to_string(TraceChannel channel) noexcept {
    switch (channel) {
        case TraceChannel::kRuntime:
            return "runtime";
        case TraceChannel::kNode:
            return "node";
        case TraceChannel::kCache:
            return "cache";
        case TraceChannel::kProcess:
            return "process";
        case TraceChannel::kArtifact:
            return "artifact";
        case TraceChannel::kScheduler:
            return "scheduler";
        case TraceChannel::kControl:
            return "control";
        case TraceChannel::kDiagnostic:
            return "diagnostic";
        case TraceChannel::kDebug:
            return "debug";
    }
    return "runtime";
}

std::string_view to_string(TraceImportance importance) noexcept {
    return importance == TraceImportance::kAuditCritical ? "audit_critical" : "telemetry";
}

TraceRecorder::TraceRecorder(TraceSessionConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

TraceRecorder::~TraceRecorder() = default;

bool TraceRecorder::enabled() const noexcept { return impl_ && impl_->config.enabled; }

Status TraceRecorder::record(TraceEvent event) noexcept {
    try {
        if (!impl_) return Status::Error(ErrorCode::kInternal, "Trace recorder is unavailable");
        if (!impl_->config.enabled) return Status::Ok();

        auto status = validate_event(event, impl_->config.max_attributes_per_event,
                                     impl_->config.max_string_bytes);
        if (!status.ok()) return status;

        std::lock_guard lock(impl_->mutex);
        if (impl_->finished) {
            return Status::Error(ErrorCode::kInvalidArgument, "Trace recorder is already finished");
        }
        if ((impl_->config.enabled_channels & channel_mask(event.channel)) == 0U) {
            ++impl_->filtered;
            return Status::Ok();
        }
        const auto event_bytes = estimated_event_bytes(event);
        if (event.importance == TraceImportance::kTelemetry &&
            (impl_->telemetry_count >= impl_->config.max_telemetry_events ||
             event_bytes >
                 impl_->config.max_telemetry_bytes -
                     std::min(impl_->config.max_telemetry_bytes, impl_->telemetry_bytes))) {
            ++impl_->dropped_telemetry;
            return Status::Ok();
        }
        if (event.importance == TraceImportance::kAuditCritical &&
            (impl_->critical_count >= impl_->config.max_critical_events ||
             event_bytes > impl_->config.max_critical_bytes -
                               std::min(impl_->config.max_critical_bytes, impl_->critical_bytes))) {
            ++impl_->rejected_critical;
            return Status::Error(ErrorCode::kResourceExhausted,
                                 "Trace audit-critical event budget exhausted");
        }

        event.sequence = impl_->next_sequence++;
        if (event.monotonic_ns <= 0) {
            event.monotonic_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count();
        }
        if (event.thread_id == 0) {
            event.thread_id = static_cast<std::uint64_t>(
                std::hash<std::thread::id>{}(std::this_thread::get_id()));
        }
        if (event.importance == TraceImportance::kAuditCritical) {
            ++impl_->critical_count;
            impl_->critical_bytes += event_bytes;
        } else {
            ++impl_->telemetry_count;
            impl_->telemetry_bytes += event_bytes;
        }
        impl_->events.push_back(std::move(event));
        return Status::Ok();
    } catch (const std::exception&) {
        return Status::Error(ErrorCode::kResourceExhausted,
                             "Unable to allocate trace event storage");
    }
}

Result<TraceSummary> TraceRecorder::finish() noexcept {
    try {
        if (!impl_) {
            return Result<TraceSummary>::Error(ErrorCode::kInternal,
                                               "Trace recorder is unavailable");
        }
        std::lock_guard lock(impl_->mutex);
        if (impl_->finished) return Result<TraceSummary>::Ok(impl_->final_summary);

        TraceSummary summary;
        summary.event_count = static_cast<std::uint64_t>(impl_->events.size());
        summary.critical_event_count = impl_->critical_count;
        summary.telemetry_event_count = impl_->telemetry_count;
        summary.dropped_telemetry_events = impl_->dropped_telemetry;
        summary.filtered_events = impl_->filtered;
        summary.rejected_critical_events = impl_->rejected_critical;

        if (!impl_->config.enabled) {
            impl_->finished = true;
            impl_->final_summary = summary;
            return Result<TraceSummary>::Ok(summary);
        }
        if (impl_->config.output_path.empty()) {
            return Result<TraceSummary>::Error(ErrorCode::kInvalidArgument,
                                               "Enabled trace requires an output path");
        }

        auto encoded = detail::encode_trace(impl_->events, std::move(summary),
                                            impl_->critical_bytes + impl_->telemetry_bytes);
        if (!encoded.ok()) return Result<TraceSummary>::Error(encoded.status());
        auto status = detail::persist_trace(impl_->config.output_path, encoded.value().bytes);
        if (!status.ok()) return Result<TraceSummary>::Error(status);
        summary = std::move(encoded.value().summary);
        summary.output_path = impl_->config.output_path;

        impl_->finished = true;
        impl_->final_summary = summary;
        return Result<TraceSummary>::Ok(summary);
    } catch (const std::exception&) {
        return Result<TraceSummary>::Error(ErrorCode::kInternal,
                                           "Unable to finalize trace artifact");
    }
}

}
