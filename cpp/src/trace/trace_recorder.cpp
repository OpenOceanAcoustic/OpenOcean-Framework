#include "openocean/trace/trace_recorder.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

namespace openocean::trace {
namespace {

constexpr std::array<char, 8> kMagic{'O', 'O', 'T', 'R', 'A', 'C', 'E', '\0'};
constexpr std::uint32_t kHeaderSize = 136;
constexpr std::size_t kDigestHexSize = 64;

Status invalid(std::string message) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message));
}

Status corrupt(std::string message) {
    return Status::Error(ErrorCode::kCacheCorrupt, std::move(message));
}

bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

Status validate_string(std::string_view value, std::size_t max_bytes, std::string_view field,
                       bool required = false) {
    if (required && value.empty()) {
        return invalid("Trace event " + std::string(field) + " must not be empty");
    }
    if (value.size() > max_bytes) {
        return invalid("Trace event " + std::string(field) + " exceeds byte limit");
    }
    if (contains_nul(value)) {
        return invalid("Trace event " + std::string(field) + " contains NUL");
    }
    return Status::Ok();
}

Status validate_event(const TraceEvent& event, std::size_t max_attributes,
                      std::size_t max_string_bytes) {
    if (event.attributes.size() > max_attributes) {
        return invalid("Trace event exceeds attribute count limit");
    }
    const std::array<std::pair<std::string_view, std::string_view>, 5> fields{{
        {"name", event.name},
        {"run_id", event.run_id},
        {"node_id", event.node_id},
        {"span_id", event.span_id},
        {"parent_span_id", event.parent_span_id},
    }};
    for (const auto& [name, value] : fields) {
        auto status = validate_string(value, max_string_bytes, name, name == "name");
        if (!status.ok()) return status;
    }
    for (const auto& [key, value] : event.attributes) {
        auto status = validate_string(key, max_string_bytes, "attribute key", true);
        if (!status.ok()) return status;
        status = validate_string(value, max_string_bytes, "attribute value");
        if (!status.ok()) return status;
    }
    return Status::Ok();
}

std::size_t estimated_event_bytes(const TraceEvent& event) noexcept {
    std::size_t size = sizeof(TraceEvent) + event.name.size() + event.run_id.size() +
                       event.node_id.size() + event.span_id.size() + event.parent_span_id.size();
    for (const auto& [key, value] : event.attributes) {
        const auto addition =
            sizeof(std::pair<const std::string, std::string>) + key.size() + value.size();
        if (addition > std::numeric_limits<std::size_t>::max() - size) {
            return std::numeric_limits<std::size_t>::max();
        }
        size += addition;
    }
    return size;
}

void append_u32(std::string& output, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        output.push_back(static_cast<char>((value >> shift) & 0xffU));
    }
}

void append_u64(std::string& output, std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        output.push_back(static_cast<char>((value >> shift) & 0xffU));
    }
}

Result<std::uint32_t> read_u32(std::string_view input, std::size_t& offset) {
    if (input.size() - std::min(input.size(), offset) < sizeof(std::uint32_t)) {
        return Result<std::uint32_t>::Error(corrupt("Trace artifact is truncated"));
    }
    std::uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(input[offset++])) << shift;
    }
    return Result<std::uint32_t>::Ok(value);
}

Result<std::uint64_t> read_u64(std::string_view input, std::size_t& offset) {
    if (input.size() - std::min(input.size(), offset) < sizeof(std::uint64_t)) {
        return Result<std::uint64_t>::Error(corrupt("Trace artifact is truncated"));
    }
    std::uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 8) {
        value |= static_cast<std::uint64_t>(static_cast<unsigned char>(input[offset++])) << shift;
    }
    return Result<std::uint64_t>::Ok(value);
}

std::string digest_bytes(std::string_view bytes) {
    hashing::HashBuilder builder;
    builder.update(bytes.data(), bytes.size());
    return builder.finalize().to_hex();
}

Result<TraceChannel> parse_channel(std::string_view text) {
    if (text == "runtime") return Result<TraceChannel>::Ok(TraceChannel::kRuntime);
    if (text == "node") return Result<TraceChannel>::Ok(TraceChannel::kNode);
    if (text == "cache") return Result<TraceChannel>::Ok(TraceChannel::kCache);
    if (text == "process") return Result<TraceChannel>::Ok(TraceChannel::kProcess);
    if (text == "artifact") return Result<TraceChannel>::Ok(TraceChannel::kArtifact);
    if (text == "scheduler") return Result<TraceChannel>::Ok(TraceChannel::kScheduler);
    if (text == "control") return Result<TraceChannel>::Ok(TraceChannel::kControl);
    if (text == "diagnostic") return Result<TraceChannel>::Ok(TraceChannel::kDiagnostic);
    if (text == "debug") return Result<TraceChannel>::Ok(TraceChannel::kDebug);
    return Result<TraceChannel>::Error(corrupt("Trace event has unknown channel"));
}

Result<TraceImportance> parse_importance(std::string_view text) {
    if (text == "telemetry") {
        return Result<TraceImportance>::Ok(TraceImportance::kTelemetry);
    }
    if (text == "audit_critical") {
        return Result<TraceImportance>::Ok(TraceImportance::kAuditCritical);
    }
    return Result<TraceImportance>::Error(corrupt("Trace event has unknown importance"));
}

// Preserve the v1 canonical JSON bytes without allocating an object tree per
// event. The JSON library remains the escaping/UTF-8 authority for complex text.
void append_json_string(std::string& output, std::string_view value) {
    const bool simple = std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return ch >= 0x20U && ch < 0x80U && ch != '"' && ch != '\\';
    });
    if (!simple) {
        output += nlohmann::json(value).dump();
        return;
    }
    output.push_back('"');
    output.append(value);
    output.push_back('"');
}
template <class Number>
void append_json_number(std::string& output, Number value) {
    std::array<char, 32> digits{};
    const auto converted = std::to_chars(digits.data(), digits.data() + digits.size(), value);
    if (converted.ec != std::errc{}) throw std::length_error("Trace integer encoding failed");
    output.append(digits.data(), converted.ptr);
}
void append_event_json(std::string& output, const TraceEvent& event) {
    output += "{\"attributes\":{";
    bool first = true;
    for (const auto& [key, value] : event.attributes) {
        if (!first) output.push_back(',');
        first = false;
        append_json_string(output, key);
        output.push_back(':');
        append_json_string(output, value);
    }
    output += "},\"channel\":";
    append_json_string(output, to_string(event.channel));
    output += ",\"importance\":";
    append_json_string(output, to_string(event.importance));
    output += ",\"monotonic_ns\":";
    append_json_number(output, event.monotonic_ns);
    output += ",\"name\":";
    append_json_string(output, event.name);
    output += ",\"node_id\":";
    append_json_string(output, event.node_id);
    output += ",\"parent_span_id\":";
    append_json_string(output, event.parent_span_id);
    output += ",\"run_id\":";
    append_json_string(output, event.run_id);
    output += ",\"sequence\":";
    append_json_number(output, event.sequence);
    output += ",\"span_id\":";
    append_json_string(output, event.span_id);
    output += ",\"thread_id\":";
    append_json_number(output, event.thread_id);
    output.push_back('}');
}

Result<TraceEvent> event_from_json(const nlohmann::json& json, const TraceReadLimits& limits) {
    if (!json.is_object()) {
        return Result<TraceEvent>::Error(corrupt("Trace event must be an object"));
    }
    try {
        TraceEvent event;
        event.sequence = json.at("sequence").get<std::uint64_t>();
        event.monotonic_ns = json.at("monotonic_ns").get<std::int64_t>();
        event.thread_id = json.at("thread_id").get<std::uint64_t>();
        auto channel = parse_channel(json.at("channel").get<std::string>());
        if (!channel.ok()) return Result<TraceEvent>::Error(channel.status());
        event.channel = channel.value();
        auto importance = parse_importance(json.at("importance").get<std::string>());
        if (!importance.ok()) return Result<TraceEvent>::Error(importance.status());
        event.importance = importance.value();
        event.name = json.at("name").get<std::string>();
        event.run_id = json.value("run_id", std::string{});
        event.node_id = json.value("node_id", std::string{});
        event.span_id = json.value("span_id", std::string{});
        event.parent_span_id = json.value("parent_span_id", std::string{});
        event.attributes = json.value("attributes", std::map<std::string, std::string>{});
        auto status =
            validate_event(event, limits.max_attributes_per_event, limits.max_string_bytes);
        if (!status.ok()) return Result<TraceEvent>::Error(corrupt(status.message()));
        return Result<TraceEvent>::Ok(std::move(event));
    } catch (const std::exception&) {
        return Result<TraceEvent>::Error(corrupt("Trace event JSON is malformed"));
    }
}

}  // namespace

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
            return invalid("Trace recorder is already finished");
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

        std::string body;
        body.reserve(impl_->critical_bytes + impl_->telemetry_bytes);
        for (const auto& event : impl_->events) {
            const auto length_position = body.size();
            append_u32(body, 0);
            append_event_json(body, event);
            const auto encoded_size = body.size() - length_position - sizeof(std::uint32_t);
            if (encoded_size > std::numeric_limits<std::uint32_t>::max()) {
                return Result<TraceSummary>::Error(ErrorCode::kResourceExhausted,
                                                   "Trace event is too large to encode");
            }
            for (unsigned byte = 0; byte < sizeof(std::uint32_t); ++byte)
                body[length_position + byte] =
                    static_cast<char>((encoded_size >> (byte * 8U)) & 0xffU);
        }
        summary.payload_digest = digest_bytes(body);
        summary.output_path = impl_->config.output_path;

        std::string file;
        file.reserve(kHeaderSize + body.size());
        file.append(kMagic.data(), kMagic.size());
        append_u32(file, kTraceFormatVersion);
        append_u32(file, kHeaderSize);
        append_u64(file, summary.event_count);
        append_u64(file, summary.critical_event_count);
        append_u64(file, summary.telemetry_event_count);
        append_u64(file, summary.dropped_telemetry_events);
        append_u64(file, summary.filtered_events);
        append_u64(file, summary.rejected_critical_events);
        append_u64(file, static_cast<std::uint64_t>(body.size()));
        file.append(summary.payload_digest);
        file.append(body);
        summary.file_size_bytes = static_cast<std::uint64_t>(file.size());

        resource::AtomicFileWriter writer(impl_->config.output_path.string());
        auto status = writer.open();
        if (!status.ok()) return Result<TraceSummary>::Error(status);
        status = writer.write(file.data(), file.size());
        if (!status.ok()) return Result<TraceSummary>::Error(status);
        status = writer.commit();
        if (!status.ok()) return Result<TraceSummary>::Error(status);

        impl_->finished = true;
        impl_->final_summary = summary;
        return Result<TraceSummary>::Ok(summary);
    } catch (const std::exception&) {
        return Result<TraceSummary>::Error(ErrorCode::kInternal,
                                           "Unable to finalize trace artifact");
    }
}

Result<TraceArtifact> read_trace_artifact(const std::filesystem::path& path,
                                          TraceReadLimits limits) noexcept {
    try {
        std::error_code ec;
        const auto file_size = std::filesystem::file_size(path, ec);
        if (ec) {
            return Result<TraceArtifact>::Error(ErrorCode::kFileNotFound,
                                                "Unable to read trace artifact");
        }
        if (file_size > limits.max_file_bytes) {
            return Result<TraceArtifact>::Error(ErrorCode::kResourceExhausted,
                                                "Trace artifact exceeds file limit");
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            return Result<TraceArtifact>::Error(ErrorCode::kIoError,
                                                "Unable to open trace artifact");
        }
        std::string bytes((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
        if (bytes.size() < kHeaderSize) {
            return Result<TraceArtifact>::Error(corrupt("Trace artifact is truncated"));
        }
        if (!std::equal(kMagic.begin(), kMagic.end(), bytes.begin())) {
            return Result<TraceArtifact>::Error(corrupt("Trace artifact magic mismatch"));
        }

        std::size_t offset = kMagic.size();
        auto version = read_u32(bytes, offset);
        if (!version.ok()) return Result<TraceArtifact>::Error(version.status());
        if (version.value() != kTraceFormatVersion) {
            return Result<TraceArtifact>::Error(corrupt("Unsupported trace format version"));
        }
        auto header_size = read_u32(bytes, offset);
        if (!header_size.ok()) return Result<TraceArtifact>::Error(header_size.status());
        if (header_size.value() != kHeaderSize) {
            return Result<TraceArtifact>::Error(corrupt("Trace header size mismatch"));
        }

        auto event_count = read_u64(bytes, offset);
        auto critical_count = read_u64(bytes, offset);
        auto telemetry_count = read_u64(bytes, offset);
        auto dropped = read_u64(bytes, offset);
        auto filtered = read_u64(bytes, offset);
        auto rejected = read_u64(bytes, offset);
        auto body_size = read_u64(bytes, offset);
        if (!event_count.ok() || !critical_count.ok() || !telemetry_count.ok() || !dropped.ok() ||
            !filtered.ok() || !rejected.ok() || !body_size.ok()) {
            return Result<TraceArtifact>::Error(corrupt("Trace header is truncated"));
        }
        if (event_count.value() > limits.max_events) {
            return Result<TraceArtifact>::Error(ErrorCode::kResourceExhausted,
                                                "Trace artifact exceeds event limit");
        }
        if (offset + kDigestHexSize > bytes.size()) {
            return Result<TraceArtifact>::Error(corrupt("Trace digest is truncated"));
        }
        const auto expected_digest = bytes.substr(offset, kDigestHexSize);
        offset += kDigestHexSize;
        if (body_size.value() != static_cast<std::uint64_t>(bytes.size() - offset)) {
            return Result<TraceArtifact>::Error(corrupt("Trace body size mismatch"));
        }
        const std::string_view body(bytes.data() + offset,
                                    static_cast<std::size_t>(body_size.value()));
        if (digest_bytes(body) != expected_digest) {
            return Result<TraceArtifact>::Error(corrupt("Trace payload digest mismatch"));
        }

        TraceArtifact artifact;
        artifact.summary.event_count = event_count.value();
        artifact.summary.critical_event_count = critical_count.value();
        artifact.summary.telemetry_event_count = telemetry_count.value();
        artifact.summary.dropped_telemetry_events = dropped.value();
        artifact.summary.filtered_events = filtered.value();
        artifact.summary.rejected_critical_events = rejected.value();
        artifact.summary.file_size_bytes = file_size;
        artifact.summary.payload_digest = expected_digest;
        artifact.summary.output_path = path;
        artifact.events.reserve(static_cast<std::size_t>(event_count.value()));

        std::size_t body_offset = 0;
        std::uint64_t last_sequence = 0;
        std::uint64_t actual_critical = 0;
        std::uint64_t actual_telemetry = 0;
        while (body_offset < body.size()) {
            auto length = read_u32(body, body_offset);
            if (!length.ok()) return Result<TraceArtifact>::Error(length.status());
            if (length.value() == 0 || length.value() > limits.max_event_bytes ||
                static_cast<std::size_t>(length.value()) > body.size() - body_offset) {
                return Result<TraceArtifact>::Error(corrupt("Trace event length is invalid"));
            }
            const auto encoded = body.substr(body_offset, length.value());
            body_offset += length.value();
            const auto json = nlohmann::json::parse(encoded, nullptr, false);
            if (json.is_discarded()) {
                return Result<TraceArtifact>::Error(corrupt("Trace event JSON is invalid"));
            }
            auto decoded = event_from_json(json, limits);
            if (!decoded.ok()) return Result<TraceArtifact>::Error(decoded.status());
            if (decoded.value().sequence == 0 || decoded.value().sequence <= last_sequence) {
                return Result<TraceArtifact>::Error(corrupt("Trace sequence is not increasing"));
            }
            last_sequence = decoded.value().sequence;
            if (decoded.value().importance == TraceImportance::kAuditCritical) {
                ++actual_critical;
            } else {
                ++actual_telemetry;
            }
            artifact.events.push_back(std::move(decoded.value()));
        }
        if (artifact.events.size() != event_count.value() ||
            actual_critical != critical_count.value() ||
            actual_telemetry != telemetry_count.value() ||
            critical_count.value() + telemetry_count.value() != event_count.value()) {
            return Result<TraceArtifact>::Error(
                corrupt("Trace summary counts do not match events"));
        }
        return Result<TraceArtifact>::Ok(std::move(artifact));
    } catch (const std::exception&) {
        return Result<TraceArtifact>::Error(ErrorCode::kIoError, "Unable to decode trace artifact");
    }
}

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

}  // namespace openocean::trace
