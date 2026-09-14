#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/simulation/checkpoint.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <tuple>
#include <utility>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

namespace openocean::simulation {
namespace {

using Json = nlohmann::json;

Status error(ErrorCode code, std::string message) {
    return Status::Error(code, std::move(message), "simulation_checkpoint");
}

bool bad_text(const std::string& value, bool required = true, std::size_t max = 4096) {
    return (required && value.empty()) || value.size() > max ||
           value.find('\0') != std::string::npos;
}

std::string digest_bytes(const std::vector<std::uint8_t>& bytes) {
    hashing::HashBuilder builder;
    builder.update(bytes.data(), bytes.size());
    return builder.finalize().to_hex();
}

std::string base64_encode(const std::vector<std::uint8_t>& bytes) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::uint32_t a = bytes[i];
        const std::uint32_t b = i + 1 < bytes.size() ? bytes.at(i + 1) : 0;
        const std::uint32_t c = i + 2 < bytes.size() ? bytes.at(i + 2) : 0;
        const auto packed = (a << 16U) | (b << 8U) | c;
        out.push_back(alphabet[(packed >> 18U) & 63U]);
        out.push_back(alphabet[(packed >> 12U) & 63U]);
        out.push_back(i + 1 < bytes.size() ? alphabet[(packed >> 6U) & 63U] : '=');
        out.push_back(i + 2 < bytes.size() ? alphabet[packed & 63U] : '=');
    }
    return out;
}

Result<std::vector<std::uint8_t>> base64_decode(const std::string& text,
                                                std::size_t max_decoded_bytes) {
    const auto max_encoded = max_decoded_bytes > (std::numeric_limits<std::size_t>::max() / 4) * 3
                                 ? std::numeric_limits<std::size_t>::max()
                                 : ((max_decoded_bytes + 2) / 3) * 4;
    if (text.size() > max_encoded || text.size() % 4 != 0)
        return Result<std::vector<std::uint8_t>>::Error(
            ErrorCode::kResourceExhausted, "inline state base64 exceeds limit or is malformed");
    auto decode = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const bool last = i + 4 == text.size();
        const int a = decode(text[i]), b = decode(text[i + 1]);
        const int c = text[i + 2] == '=' ? 0 : decode(text[i + 2]);
        const int d = text[i + 3] == '=' ? 0 : decode(text[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0 ||
            (!last && (text[i + 2] == '=' || text[i + 3] == '=')) ||
            (text[i + 2] == '=' && text[i + 3] != '='))
            return Result<std::vector<std::uint8_t>>::Error(ErrorCode::kParseError,
                                                            "inline state base64 is malformed");
        const auto packed = (static_cast<std::uint32_t>(a) << 18U) |
                            (static_cast<std::uint32_t>(b) << 12U) |
                            (static_cast<std::uint32_t>(c) << 6U) | static_cast<std::uint32_t>(d);
        out.push_back(static_cast<std::uint8_t>(packed >> 16U));
        if (text[i + 2] != '=') out.push_back(static_cast<std::uint8_t>(packed >> 8U));
        if (text[i + 3] != '=') out.push_back(static_cast<std::uint8_t>(packed));
    }
    return Result<std::vector<std::uint8_t>>::Ok(std::move(out));
}

Json event_json(const SimulationEvent& event) {
    return {{"event_id", event.event_id},
            {"target_node_id", event.target_node_id},
            {"target_pin_id", event.target_pin_id},
            {"time_ns", event.time.nanoseconds()},
            {"priority", event.priority},
            {"sequence", event.sequence},
            {"payload", base64_encode(event.payload)},
            {"payload_digest", event.payload_digest},
            {"external", event.external}};
}

Json semantic_json(const SimulationCheckpoint& value) {
    auto events = value.pending_events;
    std::sort(events.begin(), events.end(), [](const auto& a, const auto& b) {
        return std::tie(a.time, a.priority, a.sequence) < std::tie(b.time, b.priority, b.sequence);
    });
    auto states = value.node_states;
    std::sort(states.begin(), states.end(),
              [](const auto& a, const auto& b) { return a.node_id < b.node_id; });
    Json pending = Json::array();
    std::transform(events.begin(), events.end(), std::back_inserter(pending), event_json);
    Json node_states = Json::array();
    for (const auto& state : states) {
        Json item{{"node_id", state.node_id},
                  {"schema_id", state.schema_id},
                  {"schema_version", state.schema_version},
                  {"digest", state.digest}};
        if (!state.inline_bytes.empty())
            item["inline_bytes"] = base64_encode(state.inline_bytes);
        else
            item["artifact_descriptor_json"] = state.artifact_descriptor_json;
        node_states.push_back(std::move(item));
    }
    auto language = value.language_states;
    std::sort(language.begin(), language.end(),
              [](const auto& a, const auto& b) { return a.address < b.address; });
    Json language_states = Json::array();
    std::transform(language.begin(), language.end(), std::back_inserter(language_states),
                   [](const auto& state) {
                       return Json{{"address", nlohmann::json(state.address)},
                                   {"schema_id", state.schema_id},
                                   {"type_id", state.type_id},
                                   {"digest", state.digest},
                                   {"inline_bytes", base64_encode(state.inline_bytes)}};
                   });
    return {{"contract", kSimulationCheckpointContract},
            {"version", kSimulationCheckpointVersion},
            {"run_id", value.run_id},
            {"graph_id", value.graph_id},
            {"plan_id", value.plan_id},
            {"blueprint_digest", value.blueprint_digest},
            {"version_lock_digest", value.version_lock_digest},
            {"current_time_ns", value.current_time_ns},
            {"next_sequence", value.next_sequence},
            {"processed_events", value.processed_events},
            {"pending_events", std::move(pending)},
            {"clock_cursors", value.clock_cursors},
            {"external_event_log_path", value.external_event_log_path},
            {"external_event_log_digest", value.external_event_log_digest},
            {"external_event_log_cursor", value.external_event_log_cursor},
            {"node_states", std::move(node_states)},
            {"language_states", std::move(language_states)}};
}

std::string digest_json(const Json& semantic) {
    auto digest = identity::fingerprint_value("openocean.simulation_checkpoint.v3", semantic);
    if (!digest.ok()) throw std::invalid_argument(digest.status().message());
    return digest.value().to_hex();
}

Result<SimulationEvent> parse_event(const Json& item, std::size_t max_payload_bytes) {
    try {
        SimulationEvent event;
        event.event_id = item.at("event_id").get<std::string>();
        event.target_node_id = item.at("target_node_id").get<std::string>();
        event.target_pin_id = item.at("target_pin_id").get<std::string>();
        auto time = SimTime::from_nanoseconds(item.at("time_ns").get<std::int64_t>());
        if (!time.ok()) return Result<SimulationEvent>::Error(time.status());
        event.time = time.value();
        event.priority = item.at("priority").get<std::int32_t>();
        event.sequence = item.at("sequence").get<std::uint64_t>();
        auto payload = base64_decode(item.at("payload").get<std::string>(), max_payload_bytes);
        if (!payload.ok()) return Result<SimulationEvent>::Error(payload.status());
        event.payload = std::move(payload.value());
        event.payload_digest = item.at("payload_digest").get<std::string>();
        event.external = item.at("external").get<bool>();
        return Result<SimulationEvent>::Ok(std::move(event));
    } catch (const std::exception&) {
        return Result<SimulationEvent>::Error(ErrorCode::kParseError, "malformed pending event");
    }
}

}  // namespace

Status SimulationCheckpoint::validate() const {
    for (const auto* id : {&run_id, &graph_id, &plan_id, &blueprint_digest, &version_lock_digest})
        if (bad_text(*id))
            return error(ErrorCode::kInvalidArgument, "required checkpoint id is invalid");
    if (current_time_ns < 0)
        return error(ErrorCode::kInvalidArgument, "checkpoint time is negative");
    if (next_sequence == 0)
        return error(ErrorCode::kInvalidArgument, "next sequence must be nonzero");
    if (bad_text(external_event_log_path, false) || bad_text(external_event_log_digest, false))
        return error(ErrorCode::kInvalidArgument, "external event log metadata is invalid");
    if (external_event_log_path.empty() != external_event_log_digest.empty())
        return error(ErrorCode::kInvalidArgument,
                     "external event log path and digest must be paired");
    std::set<std::uint64_t> sequences;
    if (std::any_of(pending_events.begin(), pending_events.end(), [&](const auto& event) {
            return bad_text(event.event_id) || bad_text(event.target_node_id) ||
                   bad_text(event.target_pin_id) || event.sequence == 0 ||
                   event.sequence >= next_sequence || event.time.nanoseconds() < current_time_ns ||
                   !sequences.insert(event.sequence).second ||
                   (!event.payload.empty() &&
                    (bad_text(event.payload_digest) ||
                     digest_bytes(event.payload) != event.payload_digest)) ||
                   (event.payload.empty() && !event.payload_digest.empty() &&
                    digest_bytes(event.payload) != event.payload_digest);
        })) {
        return error(ErrorCode::kInvalidArgument, "pending event is invalid or duplicated");
    }
    std::set<std::string> node_ids;
    for (const auto& [id, cursor] : clock_cursors) {
        static_cast<void>(cursor);
        if (bad_text(id)) return error(ErrorCode::kInvalidArgument, "clock cursor id is invalid");
    }
    for (const auto& state : node_states) {
        if (bad_text(state.node_id) || bad_text(state.schema_id) || state.schema_version == 0 ||
            bad_text(state.digest) || !node_ids.insert(state.node_id).second)
            return error(ErrorCode::kInvalidArgument,
                         "node state identity is invalid or duplicated");
        const bool has_inline = !state.inline_bytes.empty();
        const bool has_artifact = !state.artifact_descriptor_json.empty();
        if (has_inline == has_artifact || state.inline_bytes.size() > kMaxInlineNodeStateBytes ||
            bad_text(state.artifact_descriptor_json, false, kDefaultSimulationCheckpointMaxBytes))
            return error(ErrorCode::kInvalidArgument,
                         "node state must have one bounded representation");
        if (has_inline && digest_bytes(state.inline_bytes) != state.digest)
            return error(ErrorCode::kInvalidArgument, "inline node state digest mismatch");
        if (has_artifact) {
            try {
                if (!io::parse_json_or_throw(state.artifact_descriptor_json).is_object())
                    throw std::runtime_error("type");
            } catch (const std::exception&) {
                return error(ErrorCode::kParseError, "artifact descriptor JSON is malformed");
            }
        }
    }
    std::set<runtime::StateAddress> language_addresses;
    if (std::any_of(language_states.begin(), language_states.end(), [&](const auto& state) {
            return (state.address.run_id.empty() || state.address.state_id.empty()) || bad_text(state.schema_id) ||
                   bad_text(state.type_id) || bad_text(state.digest) ||
                   state.inline_bytes.empty() ||
                   state.inline_bytes.size() > std::size_t{1024U} * 1024U ||
                   digest_bytes(state.inline_bytes) != state.digest ||
                   !language_addresses.insert(state.address).second;
        })) {
        return error(ErrorCode::kInvalidArgument, "language state identity or digest is invalid");
    }
    return Status::Ok();
}

bool SimulationCheckpoint::operator==(const SimulationCheckpoint& rhs) const {
    return semantic_json(*this) == semantic_json(rhs);
}

Status write_simulation_checkpoint(const std::filesystem::path& path,
                                   const SimulationCheckpoint& checkpoint, std::size_t max_bytes) {
    auto status = checkpoint.validate();
    if (!status.ok()) return status;
    auto document = semantic_json(checkpoint);
    document["content_digest"] = digest_json(document);
    const auto body = document.dump(2);
    if (body.size() > max_bytes)
        return error(ErrorCode::kResourceExhausted, "simulation checkpoint exceeds byte limit");
    resource::AtomicFileWriter writer(path);
    status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(body.data(), body.size());
    if (!status.ok()) return status;
    return writer.commit();
}

Result<SimulationCheckpoint> read_simulation_checkpoint(const std::filesystem::path& path,
                                                        std::size_t max_bytes) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec)
        return Result<SimulationCheckpoint>::Error(ErrorCode::kFileNotFound,
                                                   "simulation checkpoint cannot be opened");
    if (size > max_bytes)
        return Result<SimulationCheckpoint>::Error(ErrorCode::kResourceExhausted,
                                                   "simulation checkpoint exceeds byte limit");
    auto body = io::read_text_file_bounded(path, max_bytes);
    if (!body.ok()) return Result<SimulationCheckpoint>::Error(body.status());
    try {
        auto document = io::parse_json_or_throw(body.value(), {.max_bytes = max_bytes});
        const auto& source_version = document.at("version");
        if (document.at("contract").get<std::string>() != kSimulationCheckpointContract ||
            source_version != kSimulationCheckpointVersion)
            return Result<SimulationCheckpoint>::Error(
                ErrorCode::kPluginVersionMismatch,
                "unknown simulation checkpoint contract version");
        const auto expected = document.at("content_digest").get<std::string>();
        document.erase("content_digest");
        if (digest_json(document) != expected)
            return Result<SimulationCheckpoint>::Error(
                ErrorCode::kCacheCorrupt, "simulation checkpoint content digest mismatch");
        SimulationCheckpoint value;
        value.run_id = document.at("run_id").get<std::string>();
        value.graph_id = document.at("graph_id").get<std::string>();
        value.plan_id = document.at("plan_id").get<std::string>();
        value.blueprint_digest = document.at("blueprint_digest").get<std::string>();
        value.version_lock_digest = document.at("version_lock_digest").get<std::string>();
        value.current_time_ns = document.at("current_time_ns").get<std::int64_t>();
        value.next_sequence = document.at("next_sequence").get<std::uint64_t>();
        value.processed_events = document.at("processed_events").get<std::uint64_t>();
        value.clock_cursors =
            document.at("clock_cursors").get<std::map<std::string, std::uint64_t>>();
        value.external_event_log_path = document.at("external_event_log_path").get<std::string>();
        value.external_event_log_digest =
            document.at("external_event_log_digest").get<std::string>();
        value.external_event_log_cursor =
            document.at("external_event_log_cursor").get<std::uint64_t>();
        value.content_digest = expected;
        for (const auto& item : document.at("pending_events")) {
            auto parsed = parse_event(item, max_bytes);
            if (!parsed.ok()) return Result<SimulationCheckpoint>::Error(parsed.status());
            value.pending_events.push_back(std::move(parsed.value()));
        }
        for (const auto& item : document.at("node_states")) {
            NodeStateRecord state{item.at("node_id").get<std::string>(),
                                  item.at("schema_id").get<std::string>(),
                                  item.at("schema_version").get<std::uint32_t>(),
                                  item.at("digest").get<std::string>(),
                                  {},
                                  {}};
            if (item.contains("inline_bytes")) {
                auto decoded = base64_decode(item.at("inline_bytes").get<std::string>(),
                                             kMaxInlineNodeStateBytes);
                if (!decoded.ok()) return Result<SimulationCheckpoint>::Error(decoded.status());
                state.inline_bytes = std::move(decoded.value());
            }
            if (item.contains("artifact_descriptor_json"))
                state.artifact_descriptor_json =
                    item.at("artifact_descriptor_json").get<std::string>();
            value.node_states.push_back(std::move(state));
        }
        if (source_version >= 2U && document.contains("language_states")) {
            for (const auto& item : document.at("language_states")) {
                LanguageStateRecord state;
                nlohmann::json(item.at("address")).get_to(state.address);
                state.schema_id = item.at("schema_id").get<std::string>();
                state.type_id = item.at("type_id").get<std::string>();
                state.digest = item.at("digest").get<std::string>();
                auto decoded = base64_decode(item.at("inline_bytes").get<std::string>(),
                                             std::size_t{1024U} * 1024U);
                if (!decoded.ok()) return Result<SimulationCheckpoint>::Error(decoded.status());
                state.inline_bytes = std::move(decoded.value());
                value.language_states.push_back(std::move(state));
            }
        }
        auto status = value.validate();
        if (!status.ok()) return Result<SimulationCheckpoint>::Error(status);
        return Result<SimulationCheckpoint>::Ok(std::move(value));
    } catch (const std::exception&) {
        return Result<SimulationCheckpoint>::Error(
            ErrorCode::kParseError, "simulation checkpoint is malformed or truncated");
    }
}

}  // namespace openocean::simulation
