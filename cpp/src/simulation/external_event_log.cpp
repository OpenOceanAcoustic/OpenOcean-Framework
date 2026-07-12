#include "openocean/simulation/external_event_log.hpp"

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <limits>
#include <set>

namespace openocean::simulation {
namespace {

using Json = nlohmann::json;

Status log_error(ErrorCode code, std::string message) {
    return Status::Error(code, std::move(message), "external_event_log");
}

bool invalid_text(const std::string& value, bool required = true) {
    return (required && value.empty()) || value.size() > 4096 ||
           value.find('\0') != std::string::npos;
}

std::string digest_text(std::string_view text) {
    hashing::HashBuilder builder;
    builder.update(text);
    return builder.finalize().to_hex();
}

std::string digest_payload(const std::vector<std::uint8_t>& payload) {
    hashing::HashBuilder builder;
    builder.update(payload.data(), payload.size());
    return builder.finalize().to_hex();
}

Json event_json(const SimulationEvent& event) {
    return {{"event_id", event.event_id},
            {"target_node_id", event.target_node_id},
            {"target_pin_id", event.target_pin_id},
            {"time_ns", event.time.nanoseconds()},
            {"priority", event.priority},
            {"sequence", event.sequence},
            {"payload", event.payload},
            {"payload_digest", event.payload_digest},
            {"external", event.external}};
}

Json record_semantic_json(const ExternalEventRecord& record) {
    return {{"index", record.index},
            {"event", event_json(record.event)},
            {"previous_digest", record.previous_digest}};
}

std::string record_digest(const ExternalEventRecord& record) {
    return digest_text(record_semantic_json(record).dump());
}

Json log_json(const ExternalEventLog& log, bool include_content_digest) {
    Json records = Json::array();
    for (const auto& record : log.records) {
        auto value = record_semantic_json(record);
        value["record_digest"] = record.record_digest;
        records.push_back(std::move(value));
    }
    Json value{{"contract", kExternalEventLogContract},
               {"version", kExternalEventLogVersion},
               {"records", std::move(records)}};
    if (include_content_digest) value["content_digest"] = log.content_digest;
    return value;
}

Status validate_event(const SimulationEvent& event) {
    if (!event.external || event.sequence == 0 || invalid_text(event.event_id) ||
        invalid_text(event.target_node_id) || invalid_text(event.target_pin_id)) {
        return log_error(ErrorCode::kInvalidArgument,
                         "external event identity or assigned sequence is invalid");
    }
    const auto expected = digest_payload(event.payload);
    if (event.payload_digest != expected) {
        return log_error(ErrorCode::kInvalidArgument,
                         "external event payload digest mismatch");
    }
    return Status::Ok();
}

Status write_log(const std::filesystem::path& path, ExternalEventLog& log,
                 std::size_t max_bytes) {
    log.content_digest = digest_text(log_json(log, false).dump());
    const auto body = log_json(log, true).dump(2);
    if (body.size() > max_bytes) {
        return log_error(ErrorCode::kResourceExhausted,
                         "external event log exceeds byte budget");
    }
    resource::AtomicFileWriter writer(path);
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(body.data(), body.size());
    if (!status.ok()) return status;
    return writer.commit();
}

}  // namespace

ExternalEventLogWriter::ExternalEventLogWriter(std::filesystem::path path,
                                               std::size_t max_bytes)
    : path_(std::move(path)), max_bytes_(max_bytes) {}

Status ExternalEventLogWriter::append(const SimulationEvent& admitted_event) {
    auto status = validate_event(admitted_event);
    if (!status.ok()) return status;
    if (path_.empty() || max_bytes_ == 0) {
        return log_error(ErrorCode::kInvalidArgument,
                         "external event log path and byte budget are required");
    }
    if (!log_.records.empty() &&
        admitted_event.sequence <= log_.records.back().event.sequence) {
        return log_error(ErrorCode::kInvalidArgument,
                         "external event sequence must be strictly increasing");
    }

    ExternalEventRecord record;
    record.index = static_cast<std::uint64_t>(log_.records.size()) + 1;
    record.event = admitted_event;
    if (!log_.records.empty()) record.previous_digest = log_.records.back().record_digest;
    record.record_digest = record_digest(record);

    auto candidate = log_;
    candidate.records.push_back(std::move(record));
    status = write_log(path_, candidate, max_bytes_);
    if (!status.ok()) return status;
    log_ = std::move(candidate);
    return Status::Ok();
}

Result<ExternalEventLog> read_external_event_log(const std::filesystem::path& path,
                                                 std::size_t max_bytes) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) return Result<ExternalEventLog>::Error(ErrorCode::kFileNotFound,
                                                   "external event log cannot be opened");
    if (size > max_bytes) return Result<ExternalEventLog>::Error(
        ErrorCode::kResourceExhausted, "external event log exceeds byte budget");
    std::ifstream input(path, std::ios::binary);
    const std::string body((std::istreambuf_iterator<char>(input)), {});
    try {
        const auto root = Json::parse(body);
        if (root.at("contract").get<std::string>() != kExternalEventLogContract ||
            root.at("version").get<std::uint32_t>() != kExternalEventLogVersion ||
            !root.at("records").is_array()) {
            return Result<ExternalEventLog>::Error(ErrorCode::kPluginVersionMismatch,
                                                    "unsupported external event log contract");
        }
        ExternalEventLog log;
        std::set<std::uint64_t> sequences;
        std::string previous;
        std::uint64_t expected_index = 1;
        for (const auto& item : root.at("records")) {
            ExternalEventRecord record;
            record.index = item.at("index").get<std::uint64_t>();
            const auto& source = item.at("event");
            record.event.event_id = source.at("event_id").get<std::string>();
            record.event.target_node_id = source.at("target_node_id").get<std::string>();
            record.event.target_pin_id = source.at("target_pin_id").get<std::string>();
            auto time = SimTime::from_nanoseconds(source.at("time_ns").get<std::int64_t>());
            if (!time.ok()) return Result<ExternalEventLog>::Error(time.status());
            record.event.time = time.value();
            record.event.priority = source.at("priority").get<std::int32_t>();
            record.event.sequence = source.at("sequence").get<std::uint64_t>();
            record.event.payload = source.at("payload").get<std::vector<std::uint8_t>>();
            record.event.payload_digest = source.at("payload_digest").get<std::string>();
            record.event.external = source.at("external").get<bool>();
            record.previous_digest = item.at("previous_digest").get<std::string>();
            record.record_digest = item.at("record_digest").get<std::string>();
            const auto status = validate_event(record.event);
            if (!status.ok() || record.index != expected_index++ ||
                record.previous_digest != previous ||
                record.record_digest != record_digest(record) ||
                !sequences.insert(record.event.sequence).second) {
                return Result<ExternalEventLog>::Error(
                    ErrorCode::kParseError, "external event log hash chain or record is invalid");
            }
            previous = record.record_digest;
            log.records.push_back(std::move(record));
        }
        log.content_digest = root.at("content_digest").get<std::string>();
        if (invalid_text(log.content_digest) ||
            log.content_digest != digest_text(log_json(log, false).dump())) {
            return Result<ExternalEventLog>::Error(ErrorCode::kParseError,
                                                   "external event log content digest mismatch");
        }
        return Result<ExternalEventLog>::Ok(std::move(log));
    } catch (const std::exception&) {
        return Result<ExternalEventLog>::Error(ErrorCode::kParseError,
                                               "external event log JSON is malformed");
    }
}

}  // namespace openocean::simulation
