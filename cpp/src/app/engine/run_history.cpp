#include "run_history.hpp"

#include <chrono>
#include <fstream>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
namespace openocean::resource {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ResourceObservation, active_runs, queued_thread_tasks,
                                   active_thread_tasks, active_process_workers,
                                   idle_process_workers, active_worker_leases, shared_allocations,
                                   shared_bytes, managed_temp_directories)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ResourceSample, sequence, monotonic_ns, label, observation)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ResourceLedgerSummary, format_version, samples, current, peak,
                                   dropped_samples)
}  // namespace openocean::resource
namespace openocean::diagnostics {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Diagnostic, severity, code, message, run_id, node_id, pin_id,
                                   field_path, suggestion, asset_id, call_site_path)
}
namespace openocean::runtime {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ExecutionResult, total_tasks, succeeded, failed, cancelled,
                                   paused, skipped_by_cache, skipped_by_resume, skipped_by_control,
                                   handled_failures, completed_with_recovery, all_succeeded)
}
namespace openocean::app {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(EngineEvent, sequence, run_id, node_id, type, message,
                                   outcome_id, outcome_class, route_kind, target_node_id,
                                   target_pin_id, failure_handled)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(EngineEvents, events, dropped_count, next_sequence,
                                                exhausted)
}  // namespace openocean::app
namespace openocean::debug {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(DebugBoundary, kind, asset_id, call_site_path, node_id,
                                   interface_asset_id, method_id, cache_hit, frame_id)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(DebugSessionStatus, debug_session_id, run_id, state,
                                   pause_reason, step_mode, breakpoint_id, boundary,
                                   command_sequence, breakpoint_hit_count, message)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(DebugCallFrame, frame_id, asset_id, asset_digest, call_site_path,
                                   current_node_id, source_node_id)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(DebugWatchValue, watch_id, type_id, schema_id, preview, digest,
                                   bytes, truncated, pending, attributes)
}  // namespace openocean::debug
namespace openocean::app::engine {
namespace {
using Object = nlohmann::json;
Object encode_status(const EngineRunStatus& value) {
    Object result;
    result["session_id"] = value.session_id;
    result["run_id"] = value.run_id;
    result["lifecycle"] = value.lifecycle;
    result["stage"] = value.stage;
    result["status"] = value.status;
    result["execution"] = value.execution;
    result["event_count"] = value.event_count;
    result["dropped_event_count"] = value.dropped_event_count;
    result["stage_timings_us"] = value.stage_timings_us;
    result["compile_cache_hit"] = value.compile_cache_hit;
    result["diagnostics"] = value.diagnostics;
    result["resources"] = value.resources;
    result["snapshot_path"] = value.snapshot_path.string();
    result["report_path"] = value.report_path.string();
    result["trace_path"] = value.trace_path.string();
    result["trace_summary"] = nullptr;
    if (value.trace_summary) {
        const auto& item = *value.trace_summary;
        Object detail;
        detail["format_version"] = item.format_version;
        detail["event_count"] = item.event_count;
        detail["critical_event_count"] = item.critical_event_count;
        detail["telemetry_event_count"] = item.telemetry_event_count;
        detail["dropped_telemetry_events"] = item.dropped_telemetry_events;
        detail["filtered_events"] = item.filtered_events;
        detail["rejected_critical_events"] = item.rejected_critical_events;
        detail["file_size_bytes"] = item.file_size_bytes;
        detail["payload_digest"] = item.payload_digest;
        detail["output_path"] = item.output_path.string();
        result["trace_summary"] = std::move(detail);
    }
    result["simulation"] = nullptr;
    if (value.simulation) {
        const auto& item = *value.simulation;
        Object detail;
        detail["state"] = item.state;
        detail["processed_events"] = item.processed_events;
        detail["emitted_events"] = item.emitted_events;
        detail["pending_events"] = item.pending_events;
        detail["external_event_log_digest"] = item.external_event_log_digest;
        detail["current_time_ns"] =
            item.current_time_ns ? Object(*item.current_time_ns) : Object(nullptr);
        detail["checkpoint_path"] = item.checkpoint_path.string();
        detail["external_event_log_path"] = item.external_event_log_path.string();
        result["simulation"] = std::move(detail);
    }
    return result;
}
EngineRunStatus decode_status(const Object& value) {
    EngineRunStatus result;
    value.at("session_id").get_to(result.session_id);
    value.at("run_id").get_to(result.run_id);
    value.at("lifecycle").get_to(result.lifecycle);
    value.at("stage").get_to(result.stage);
    value.at("status").get_to(result.status);
    value.at("execution").get_to(result.execution);
    value.at("event_count").get_to(result.event_count);
    value.at("dropped_event_count").get_to(result.dropped_event_count);
    if (value.contains("stage_timings_us"))
        value.at("stage_timings_us").get_to(result.stage_timings_us);
    result.compile_cache_hit = value.value("compile_cache_hit", false);
    value.at("diagnostics").get_to(result.diagnostics);
    value.at("resources").get_to(result.resources);
    result.snapshot_path = value.at("snapshot_path").get<std::string>();
    result.report_path = value.at("report_path").get<std::string>();
    result.trace_path = value.at("trace_path").get<std::string>();
    if (!value.at("trace_summary").is_null()) {
        result.trace_summary.emplace();
        auto& item = *result.trace_summary;
        const auto& detail = value.at("trace_summary");
        detail.at("format_version").get_to(item.format_version);
        detail.at("event_count").get_to(item.event_count);
        detail.at("critical_event_count").get_to(item.critical_event_count);
        detail.at("telemetry_event_count").get_to(item.telemetry_event_count);
        detail.at("dropped_telemetry_events").get_to(item.dropped_telemetry_events);
        detail.at("filtered_events").get_to(item.filtered_events);
        detail.at("rejected_critical_events").get_to(item.rejected_critical_events);
        detail.at("file_size_bytes").get_to(item.file_size_bytes);
        detail.at("payload_digest").get_to(item.payload_digest);
        item.output_path = detail.at("output_path").get<std::string>();
    }
    if (!value.at("simulation").is_null()) {
        result.simulation.emplace();
        auto& item = *result.simulation;
        const auto& detail = value.at("simulation");
        detail.at("state").get_to(item.state);
        detail.at("processed_events").get_to(item.processed_events);
        detail.at("emitted_events").get_to(item.emitted_events);
        detail.at("pending_events").get_to(item.pending_events);
        detail.at("external_event_log_digest").get_to(item.external_event_log_digest);
        if (!detail.at("current_time_ns").is_null())
            item.current_time_ns = detail.at("current_time_ns").get<std::int64_t>();
        item.checkpoint_path = detail.at("checkpoint_path").get<std::string>();
        item.external_event_log_path = detail.at("external_event_log_path").get<std::string>();
    }
    return result;
}
Result<Object> read_history(const std::filesystem::path& path) {
    auto text = io::read_text_file_bounded(path, 64U * 1024U * 1024U);
    if (!text.ok()) return Result<Object>::Error(text.status());
    auto parsed = io::parse_json(text.value(), {.max_bytes = 64U * 1024U * 1024U});
    if (!parsed.ok()) return Result<Object>::Error(parsed.status());
    if (parsed.value().value("format", "") != "openocean.run_history.v1")
        return Result<Object>::Error(ErrorCode::kCacheCorrupt, "unsupported run history");
    return Result<Object>::Ok(std::move(parsed).value());
}
}  // namespace
std::filesystem::path RunHistory::path(const std::string& run_id) const {
    hashing::HashBuilder hash;
    hash.update(run_id.data(), run_id.size());
    return root_ / (hash.finalize().to_hex() + ".json");
}
Status RunHistory::publish_debug(const RunDebugHistory& value) const try {
    Object object{{"format", "openocean.run_debug_history.v1"},
                  {"status", value.status},
                  {"frames", value.frames},
                  {"watches", value.watches}};
    auto encoded = object.dump();
    if (encoded.size() > 64U * 1024U * 1024U)
        return Status::Error(ErrorCode::kResourceExhausted,
                             "debug history exceeds publication budget");
    const auto target = root_ / "debug" / path(value.status.debug_session_id).filename();
    std::filesystem::create_directories(target.parent_path());
    resource::AtomicFileWriter writer(target);
    auto status = writer.open();
    if (status.ok()) status = writer.write(encoded.data(), encoded.size());
    if (status.ok()) status = writer.commit();
    return status;
} catch (const std::exception& error) {
    return Status::Error(ErrorCode::kIoError, error.what());
}
Result<RunDebugHistory> RunHistory::debug(const std::string& id) const try {
    auto text =
        io::read_text_file_bounded(root_ / "debug" / path(id).filename(), 64U * 1024U * 1024U);
    if (!text.ok()) return Result<RunDebugHistory>::Error(text.status());
    auto object = io::parse_json(text.value(), {.max_bytes = 64U * 1024U * 1024U});
    if (!object.ok()) return Result<RunDebugHistory>::Error(object.status());
    if (object.value().at("format") != "openocean.run_debug_history.v1")
        return Result<RunDebugHistory>::Error(ErrorCode::kCacheCorrupt,
                                              "unsupported debug history");
    RunDebugHistory result{object.value().at("status").get<debug::DebugSessionStatus>(),
                           object.value().at("frames").get<std::vector<debug::DebugCallFrame>>(),
                           object.value().at("watches").get<std::vector<debug::DebugWatchValue>>()};
    if (result.status.debug_session_id != id)
        return Result<RunDebugHistory>::Error(ErrorCode::kCacheCorrupt,
                                              "debug history identity mismatch");
    return Result<RunDebugHistory>::Ok(std::move(result));
} catch (const std::exception& error) {
    return Result<RunDebugHistory>::Error(ErrorCode::kCacheCorrupt, error.what());
}
Result<bool> RunHistory::contains(const std::string& run_id) const {
    std::error_code error;
    const bool exists = std::filesystem::exists(path(run_id), error);
    if (error) return Result<bool>::Error(ErrorCode::kIoError, error.message());
    // An interrupted run may have committed journal segments without a summary.
    auto directory = path(run_id);
    directory.replace_extension();
    const bool journal_exists = std::filesystem::exists(directory, error);
    if (error) return Result<bool>::Error(ErrorCode::kIoError, error.message());
    return Result<bool>::Ok(exists || journal_exists);
}
RunEventJournal::RunEventJournal(std::filesystem::path root, std::string run_id,
                                 std::size_t max_pending_records, std::size_t max_pending_bytes)
    : max_pending_records_(std::max<std::size_t>(1, max_pending_records)),
      max_pending_bytes_(std::max<std::size_t>(1, max_pending_bytes)) {
    hashing::HashBuilder hash;
    hash.update(run_id.data(), run_id.size());
    root_ = std::move(root) / hash.finalize().to_hex();
    writer_ = std::thread([this] { writer_loop(); });
}
RunEventJournal::~RunEventJournal() { stop_and_join(); }
Status RunEventJournal::append(const EngineEvent& event) try {
    auto line = nlohmann::json(event).dump() + "\n";
    std::unique_lock lock(mutex_);
    if (!accepting_)
        return Status::Error(ErrorCode::kInvalidArgument, "event journal is already finalized");
    if (received_sequence_ == UINT64_MAX || event.sequence != received_sequence_ + 1) {
        incomplete_ = true;
        return failure_ =
                   Status::Error(ErrorCode::kCacheCorrupt, "event journal sequence discontinuity");
    }
    if (line.size() > 1024U * 1024U || line.size() > max_pending_bytes_) {
        incomplete_ = true;
        return failure_ = Status::Error(
                   ErrorCode::kResourceExhausted,
                   "event journal pending/record budget exceeded; history is incomplete");
    }
    const auto has_capacity = [&] {
        return pending_.size() < max_pending_records_ &&
               line.size() <= max_pending_bytes_ - pending_bytes_;
    };
    if (failure_.ok()) {
        capacity_available_.wait(
            lock, [&] { return has_capacity() || !failure_.ok() || stop_requested_; });
    }
    if (!has_capacity()) {
        incomplete_ = true;
        return failure_ = Status::Error(
                   ErrorCode::kResourceExhausted,
                   "event journal pending/record budget exceeded; history is incomplete");
    }
    pending_bytes_ += line.size();
    pending_.push_back({event.sequence, std::move(line)});
    received_sequence_ = event.sequence;
    work_available_.notify_one();
    return failure_;
} catch (const std::exception& error) {
    std::lock_guard lock(mutex_);
    incomplete_ = true;
    failure_ = Status::Error(ErrorCode::kIoError, error.what());
    return failure_;
}
Status RunEventJournal::write_segment(const std::vector<PendingRecord>& records) try {
    if (records.empty()) return Status::Ok();
    std::filesystem::create_directories(root_);
    std::size_t segment_index = 0;
    {
        std::lock_guard lock(mutex_);
        segment_index = segment_records_.size();
    }
    auto target = root_ / (std::to_string(segment_index) + ".ndjson");
    hashing::HashBuilder digest;
    for (const auto& record : records) digest.update(record.line);
    const auto payload_digest = digest.finalize().to_hex();
    resource::AtomicFileWriter writer(target);
    auto status = writer.open();
    for (const auto& record : records)
        if (status.ok()) status = writer.write(record.line.data(), record.line.size());
    if (status.ok()) status = writer.commit();
    if (!status.ok()) return status;
    std::lock_guard lock(mutex_);
    segment_records_.push_back({std::move(target), records.front().sequence,
                                records.back().sequence, records.size(), payload_digest});
    return Status::Ok();
} catch (const std::exception& error) {
    return Status::Error(ErrorCode::kIoError, error.what());
}
void RunEventJournal::writer_loop() noexcept {
    for (;;) {
        std::vector<PendingRecord> batch;
        std::size_t batch_bytes = 0;
        {
            std::unique_lock lock(mutex_);
            work_available_.wait(
                lock, [&] { return stop_requested_ || !pending_.empty() || !failure_.ok(); });
            if (!failure_.ok() || (stop_requested_ && pending_.empty())) break;
            if (!stop_requested_ && pending_.size() < 64 && pending_bytes_ < 1024U * 1024U) {
                work_available_.wait_for(lock, std::chrono::milliseconds(10), [&] {
                    return stop_requested_ || !failure_.ok() || pending_.size() >= 64 ||
                           pending_bytes_ >= 1024U * 1024U;
                });
            }
            if (!failure_.ok() || (stop_requested_ && pending_.empty())) break;
            for (const auto& record : pending_) {
                if (batch.size() >= 64 ||
                    (!batch.empty() && record.line.size() > 1024U * 1024U - batch_bytes))
                    break;
                batch_bytes += record.line.size();
                batch.push_back(record);
            }
        }
        const auto written = write_segment(batch);
        std::lock_guard lock(mutex_);
        if (!written.ok()) {
            failure_ = written;
            capacity_available_.notify_all();
            break;
        }
        for (std::size_t index = 0; index < batch.size(); ++index) pending_.pop_front();
        pending_bytes_ -= batch_bytes;
        capacity_available_.notify_all();
    }
    std::lock_guard lock(mutex_);
    capacity_available_.notify_all();
}
void RunEventJournal::stop_and_join() noexcept {
    {
        std::lock_guard lock(mutex_);
        accepting_ = false;
        stop_requested_ = true;
        work_available_.notify_all();
    }
    if (writer_.joinable()) writer_.join();
}
Status RunEventJournal::finish() try {
    stop_and_join();
    std::lock_guard lock(mutex_);
    if (incomplete_)
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "journal has an unretained event; explicit reconciliation required");
    return failure_;
} catch (const std::exception& error) {
    return Status::Error(ErrorCode::kIoError, error.what());
}
Status RunEventJournal::recover(std::uint64_t expected_next_sequence) {
    stop_and_join();
    std::vector<RunEventSegment> committed;
    {
        std::lock_guard lock(mutex_);
        if (incomplete_ || received_sequence_ == UINT64_MAX ||
            received_sequence_ + 1 != expected_next_sequence)
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "journal recovery cannot prove complete event history");
        committed = segment_records_;
    }
    for (const auto& segment : committed) {
        auto content = io::read_text_file_bounded(segment.path, 1024U * 1024U);
        if (!content.ok()) return content.status();
        hashing::HashBuilder digest;
        digest.update(content.value());
        if (digest.finalize().to_hex() != segment.payload_digest)
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "committed journal segment changed during recovery");
    }
    {
        std::lock_guard lock(mutex_);
        failure_ = Status::Ok();
    }
    for (;;) {
        std::vector<PendingRecord> batch;
        std::size_t batch_bytes = 0;
        {
            std::lock_guard lock(mutex_);
            for (const auto& record : pending_) {
                if (batch.size() >= 64 ||
                    (!batch.empty() && record.line.size() > 1024U * 1024U - batch_bytes))
                    break;
                batch_bytes += record.line.size();
                batch.push_back(record);
            }
        }
        if (batch.empty()) break;
        const auto written = write_segment(batch);
        if (!written.ok()) {
            std::lock_guard lock(mutex_);
            return failure_ = written;
        }
        std::lock_guard lock(mutex_);
        for (std::size_t index = 0; index < batch.size(); ++index) pending_.pop_front();
        pending_bytes_ -= batch_bytes;
    }
    return Status::Ok();
}
std::vector<std::filesystem::path> RunEventJournal::segments() const {
    std::lock_guard lock(mutex_);
    std::vector<std::filesystem::path> result;
    result.reserve(segment_records_.size());
    for (const auto& segment : segment_records_) result.push_back(segment.path);
    return result;
}
std::vector<RunEventSegment> RunEventJournal::segment_records() const {
    std::lock_guard lock(mutex_);
    return segment_records_;
}
Status RunHistory::publish(const EngineRunStatus& status, const EngineEvents& events,
                           const std::vector<RunEventSegment>& segments) const try {
    Object value{{"format", "openocean.run_history.v1"},
                 {"status", encode_status(status)},
                 {"events", events}};
    value["event_segments"] = Object::array();
    for (const auto& segment : segments) {
        value["event_segments"].push_back(
            {{"path", segment.path.lexically_relative(root_).generic_string()},
             {"first_sequence", segment.first_sequence},
             {"last_sequence", segment.last_sequence},
             {"count", segment.count},
             {"payload_digest", segment.payload_digest}});
    }
    auto text = value.dump();
    if (text.size() > 64U * 1024U * 1024U)
        return Status::Error(ErrorCode::kResourceExhausted,
                             "run history publication exceeds 64 MiB; retained for reconciliation");
    std::filesystem::create_directories(root_);
    resource::AtomicFileWriter writer(path(status.run_id));
    auto written = writer.open();
    if (written.ok()) written = writer.write(text.data(), text.size());
    if (written.ok()) written = writer.commit();
    return written;
} catch (const std::exception& error) {
    return Status::Error(ErrorCode::kIoError, error.what());
}
Result<EngineRunStatus> RunHistory::status(const std::string& run_id) const try {
    auto value = read_history(path(run_id));
    if (!value.ok()) return Result<EngineRunStatus>::Error(value.status());
    auto status = decode_status(value.value().at("status"));
    if (status.run_id != run_id)
        return Result<EngineRunStatus>::Error(ErrorCode::kCacheCorrupt,
                                              "history run identity mismatch");
    return Result<EngineRunStatus>::Ok(std::move(status));
} catch (const std::exception& error) {
    return Result<EngineRunStatus>::Error(ErrorCode::kCacheCorrupt, error.what());
}
Result<EngineEvents> RunHistory::events(const std::string& run_id, std::uint64_t after,
                                        std::size_t limit) const try {
    if (limit == 0 || limit > 1000)
        return Result<EngineEvents>::Error(ErrorCode::kInvalidArgument,
                                           "event page limit must be between 1 and 1000");
    auto value = read_history(path(run_id));
    if (!value.ok()) return Result<EngineEvents>::Error(value.status());
    if (value.value().at("status").at("run_id") != run_id)
        return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                           "history run identity mismatch");
    auto events = value.value().at("events").get<EngineEvents>();
    events.next_sequence = after;
    events.exhausted = true;
    if (value.value().contains("event_segments") && !value.value().at("event_segments").empty()) {
        events.events.clear();
        events.dropped_count = 0;
        const auto published_next = value.value().at("events").value("next_sequence", 1ULL);
        const auto published_last = published_next == 0 ? 0 : published_next - 1;
        const bool indexed = value.value().at("event_segments").front().is_object();
        std::uint64_t expected_sequence = 1;
        bool page_full = false;
        for (const auto& entry : value.value().at("event_segments")) {
            const std::filesystem::path relative =
                indexed ? entry.at("path").get<std::string>() : entry.get<std::string>();
            if (relative.empty() || relative.is_absolute() ||
                relative.lexically_normal() != relative ||
                std::find(relative.begin(), relative.end(), "..") != relative.end())
                return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                   "invalid event journal path");
            std::uint64_t first_sequence = expected_sequence;
            std::uint64_t last_sequence = UINT64_MAX;
            std::size_t expected_count = 0;
            std::string expected_digest;
            if (indexed) {
                first_sequence = entry.at("first_sequence").get<std::uint64_t>();
                last_sequence = entry.at("last_sequence").get<std::uint64_t>();
                expected_count = entry.at("count").get<std::size_t>();
                expected_digest = entry.at("payload_digest").get<std::string>();
                if (first_sequence != expected_sequence || first_sequence == 0 ||
                    last_sequence < first_sequence || expected_count == 0 ||
                    last_sequence - first_sequence + 1 != expected_count ||
                    expected_digest.size() != 64)
                    return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                       "event journal segment index is invalid");
                expected_sequence = last_sequence == UINT64_MAX ? UINT64_MAX : last_sequence + 1;
                if (last_sequence <= after) continue;
            }
            std::ifstream input(root_ / relative, std::ios::binary);
            if (!input)
                return Result<EngineEvents>::Error(ErrorCode::kFileNotFound,
                                                   "event journal is missing");
            std::string line;
            std::string content;
            char byte{};
            std::size_t actual_count = 0;
            auto segment_sequence = first_sequence;
            while (input.get(byte)) {
                content.push_back(byte);
                if (byte != '\n') {
                    if (line.size() >= 1024U * 1024U)
                        return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                           "event journal line exceeds limit");
                    line.push_back(byte);
                    continue;
                }
                auto decoded = io::parse_json(line, {.max_bytes = 1024U * 1024U});
                if (!decoded.ok()) return Result<EngineEvents>::Error(decoded.status());
                auto event = decoded.value().get<EngineEvent>();
                if (event.run_id != run_id)
                    return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                       "event journal run identity mismatch");
                if (event.sequence != segment_sequence || segment_sequence == UINT64_MAX)
                    return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                       "event journal sequence discontinuity");
                ++segment_sequence;
                ++actual_count;
                if (event.sequence > after && events.events.size() < limit)
                    events.events.push_back(std::move(event));
                line.clear();
            }
            if (!input.eof() || !line.empty())
                return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                   "event journal is truncated");
            if (indexed) {
                hashing::HashBuilder digest;
                digest.update(content);
                if (actual_count != expected_count || segment_sequence - 1 != last_sequence ||
                    digest.finalize().to_hex() != expected_digest)
                    return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt,
                                                       "event journal segment content mismatch");
            } else {
                expected_sequence = segment_sequence;
            }
            if (events.events.size() == limit) {
                page_full = true;
                break;
            }
        }
        if (indexed && !page_full && expected_sequence != published_next)
            return Result<EngineEvents>::Error(
                ErrorCode::kCacheCorrupt, "event journal count differs from published history");
        if (!indexed && !page_full && expected_sequence != published_next)
            return Result<EngineEvents>::Error(
                ErrorCode::kCacheCorrupt, "event journal count differs from published history");
        if (!events.events.empty()) events.next_sequence = events.events.back().sequence;
        events.exhausted = events.next_sequence >= published_last;
        return Result<EngineEvents>::Ok(std::move(events));
    }
    std::erase_if(events.events, [&](const auto& event) { return event.sequence <= after; });
    if (events.events.size() > limit) events.events.resize(limit);
    if (!events.events.empty()) events.next_sequence = events.events.back().sequence;
    const auto published_next = value.value().at("events").value("next_sequence", 1ULL);
    const auto published_last = published_next == 0 ? 0 : published_next - 1;
    events.exhausted = events.next_sequence >= published_last;
    return Result<EngineEvents>::Ok(std::move(events));
} catch (const std::exception& error) {
    return Result<EngineEvents>::Error(ErrorCode::kCacheCorrupt, error.what());
}
}  // namespace openocean::app::engine
