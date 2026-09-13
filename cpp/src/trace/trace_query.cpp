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


namespace openocean::trace {

Result<TraceEventPage> query_trace_artifact(const TraceArtifact& artifact,
                                            const TraceEventQuery& query) noexcept {
    try {
        if (query.limit == 0 || query.limit > 1000) {
            return Result<TraceEventPage>::Error(ErrorCode::kInvalidArgument,
                                                 "Trace query limit must be between 1 and 1000");
        }
        std::uint64_t previous_sequence = 0;
        for (const auto& event : artifact.events) {
            if (event.sequence == 0 || event.sequence <= previous_sequence) {
                return Result<TraceEventPage>::Error(
                    ErrorCode::kCacheCorrupt,
                    "Trace query source sequence is not strictly increasing");
            }
            previous_sequence = event.sequence;
        }

        const auto matches = [&](const TraceEvent& event) {
            if (!query.channels.empty() && std::find(query.channels.begin(), query.channels.end(),
                                                     event.channel) == query.channels.end()) {
                return false;
            }
            if (!query.node_id.empty() && event.node_id != query.node_id) return false;
            if (!query.event_name.empty() && event.name != query.event_name) return false;
            return true;
        };

        TraceEventPage page;
        page.summary = artifact.summary;
        page.next_sequence = query.after_sequence;
        page.exhausted = true;
        for (const auto& event : artifact.events) {
            if (event.sequence <= query.after_sequence || !matches(event)) continue;
            if (page.events.size() == query.limit) {
                page.exhausted = false;
                break;
            }
            page.next_sequence = event.sequence;
            page.events.push_back(event);
        }
        return Result<TraceEventPage>::Ok(std::move(page));
    } catch (const std::exception&) {
        return Result<TraceEventPage>::Error(ErrorCode::kInternal,
                                             "Unable to query trace artifact");
    }
}

}
