#include "openocean/runtime/hybrid_checkpoint.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <set>
#include <tuple>

#include "openocean/cache/fingerprint.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/versioning/version_lock.hpp"
#include "openocean/wire/stable_abi.hpp"

namespace openocean::runtime {
namespace {

using OrderedJson = nlohmann::ordered_json;

constexpr std::size_t kMaxCheckpointBytes = std::size_t{128} * 1024U * 1024U;
constexpr std::size_t kMaxScopedDataBytes = std::size_t{64} * 1024U * 1024U;
constexpr std::size_t kMaxScopedDataEntries = 4096;
constexpr std::size_t kMaxLoopFrames = 4096;
constexpr std::size_t kMaxStorageKeyBytes = 4096;

Status checkpoint_error(ErrorCode code, std::string message, std::string field = {}) {
    return Status::Error(code, std::move(message),
                         field.empty() ? "runtime.hybrid_checkpoint" : std::move(field));
}

std::uint64_t invocation_number(const nlohmann::json& value) {
    if (!value.is_number_unsigned() &&
        !(value.is_number_integer() && value.get<std::int64_t>() >= 0))
        throw std::invalid_argument("checkpoint invocation must be a nonnegative integer");
    const auto result = value.get<std::uint64_t>();
    if (result == std::numeric_limits<std::uint64_t>::max())
        throw std::invalid_argument("checkpoint invocation counter is exhausted");
    return result;
}

ContextSegmentKind segment_kind_from_string(std::string_view value) noexcept {
    if (value == "root") return ContextSegmentKind::kRoot;
    if (value == "event") return ContextSegmentKind::kEvent;
    if (value == "call") return ContextSegmentKind::kCallFrame;
    if (value == "branch") return ContextSegmentKind::kBranch;
    if (value == "iteration") return ContextSegmentKind::kLoopIteration;
    if (value == "activation") return ContextSegmentKind::kNodeActivation;
    return static_cast<ContextSegmentKind>(255);
}

OrderedJson context_json(const ContextAddress& address) {
    OrderedJson result = OrderedJson::array();
    for (const auto& segment : address.segments()) {
        result.push_back(
            {{"kind", std::string(to_string(segment.kind))}, {"value", segment.value}});
    }
    return result;
}

Result<ContextAddress> context_from_json(const OrderedJson& json) noexcept {
    try {
        if (!json.is_array()) {
            return Result<ContextAddress>::Error(checkpoint_error(
                ErrorCode::kSchemaViolation, "Checkpoint context must be an array"));
        }
        std::vector<ContextSegment> segments;
        segments.reserve(json.size());
        for (const auto& item : json) {
            const auto kind = segment_kind_from_string(item.value("kind", ""));
            if (static_cast<std::uint8_t>(kind) == 255U) {
                return Result<ContextAddress>::Error(checkpoint_error(
                    ErrorCode::kSchemaViolation, "Checkpoint context has an unknown segment kind"));
            }
            segments.push_back({kind, item.value("value", "")});
        }
        return ContextAddress::from_segments(std::move(segments));
    } catch (const std::exception& error) {
        return Result<ContextAddress>::Error(checkpoint_error(
            ErrorCode::kJsonSyntax, std::string("Invalid checkpoint context: ") + error.what()));
    }
}

OrderedJson token_json(const ExecutionToken& token) {
    OrderedJson json{{"activation_id", token.activation_id},
                     {"context", context_json(token.context)},
                     {"source_node_id", token.source_node_id},
                     {"source_exec_pin", token.source_exec_pin},
                     {"target_node_id", token.target_node_id},
                     {"target_exec_pin", token.target_exec_pin},
                     {"parallel_group_id", token.parallel_group_id},
                     {"parallel_branch_id", token.parallel_branch_id},
                     {"sequence", token.sequence},
                     {"priority", token.priority}};
    json["simulation_time_ns"] = token.simulation_time_ns.has_value()
                                     ? OrderedJson(*token.simulation_time_ns)
                                     : OrderedJson(nullptr);
    return json;
}

Result<ExecutionToken> token_from_json(const OrderedJson& json) noexcept {
    try {
        auto context = context_from_json(json.at("context"));
        if (!context.ok()) return Result<ExecutionToken>::Error(context.status());
        ExecutionToken token;
        token.activation_id = json.value("activation_id", "");
        token.context = std::move(context).value();
        token.source_node_id = json.value("source_node_id", "");
        token.source_exec_pin = json.value("source_exec_pin", "");
        token.target_node_id = json.value("target_node_id", "");
        token.target_exec_pin = json.value("target_exec_pin", "");
        token.parallel_group_id = json.value("parallel_group_id", "");
        token.parallel_branch_id = json.value("parallel_branch_id", "");
        token.sequence = json.value("sequence", std::uint64_t{0});
        token.priority = json.value("priority", std::int32_t{0});
        if (json.contains("simulation_time_ns") && !json["simulation_time_ns"].is_null()) {
            token.simulation_time_ns = json["simulation_time_ns"].get<std::int64_t>();
        }
        if (token.activation_id.empty() || token.target_node_id.empty()) {
            return Result<ExecutionToken>::Error(
                checkpoint_error(ErrorCode::kSchemaViolation,
                                 "Checkpoint token requires activation_id and target_node_id"));
        }
        return Result<ExecutionToken>::Ok(std::move(token));
    } catch (const std::exception& error) {
        return Result<ExecutionToken>::Error(checkpoint_error(
            ErrorCode::kJsonSyntax, std::string("Invalid checkpoint token: ") + error.what()));
    }
}

OrderedJson payload_json(const HybridExecutionCheckpoint& checkpoint) {
    OrderedJson json{{"format", checkpoint.format},
                     {"version", checkpoint.version},
                     {"context_schema_version", checkpoint.context_schema_version},
                     {"source_run_id", checkpoint.source_run_id},
                     {"plan_id", checkpoint.plan_id},
                     {"plan_digest", checkpoint.plan_digest},
                     {"blueprint_digest", checkpoint.blueprint_digest},
                     {"version_lock_digest", checkpoint.version_lock_digest},
                     {"next_sequence", checkpoint.next_sequence},
                     {"next_activation_sequence", checkpoint.next_activation_sequence},
                     {"processed_tokens", checkpoint.processed_tokens},
                     {"pending_tokens", OrderedJson::array()},
                     {"loops", OrderedJson::array()},
                     {"parallel_joins", OrderedJson::array()},
                     {"scoped_data", OrderedJson::array()},
                     {"succeeded_nodes", checkpoint.succeeded_nodes},
                     {"handled_failure_nodes", checkpoint.handled_failure_nodes},
                     {"nested_recovery", checkpoint.nested_recovery}};
    json["pending_call"] =
        checkpoint.pending_call ? token_json(*checkpoint.pending_call) : OrderedJson(nullptr);
    json["language_checkpoint_json"] = checkpoint.language_checkpoint_json;
    for (const auto& token : checkpoint.pending_tokens) {
        json["pending_tokens"].push_back(token_json(token));
    }
    for (const auto& loop : checkpoint.loops) {
        json["loops"].push_back({{"node_id", loop.node_id},
                                 {"parent", context_json(loop.parent)},
                                 {"items", loop.items},
                                 {"index", loop.index},
                                 {"elapsed_ms", loop.elapsed_ms}});
    }
    for (const auto& join : checkpoint.parallel_joins) {
        json["parallel_joins"].push_back({{"group_id", join.group_id},
                                          {"parent", context_json(join.parent)},
                                          {"arrived_branch_ids", join.arrived_branch_ids}});
    }
    for (const auto& [key, bytes] : checkpoint.scoped_data) {
        json["scoped_data"].push_back({{"address", nlohmann::json(key)},
                                       {"bytes", bytes.size()},
                                       {"base64", wire::base64_encode(bytes)}});
    }
    return json;
}

std::string digest_json(const OrderedJson& json) {
    auto digest = identity::fingerprint_value("openocean.hybrid_execution_checkpoint.v5", json);
    if (!digest.ok()) throw std::invalid_argument(digest.status().message());
    return digest.value().to_hex();
}

Status validate_checkpoint(const HybridExecutionCheckpoint& checkpoint) {
    if (checkpoint.format != kHybridCheckpointFormat ||
        checkpoint.version != kHybridCheckpointVersion) {
        return checkpoint_error(ErrorCode::kPluginVersionMismatch,
                                "Unsupported hybrid checkpoint format or version");
    }
    if (checkpoint.context_schema_version == 0 || checkpoint.source_run_id.empty() ||
        checkpoint.plan_id.empty() || checkpoint.plan_digest.empty() ||
        checkpoint.version_lock_digest.empty()) {
        return checkpoint_error(ErrorCode::kSchemaViolation,
                                "Hybrid checkpoint identity facts are incomplete");
    }
    if (checkpoint.pending_tokens.size() > 1'000'000U || checkpoint.loops.size() > kMaxLoopFrames ||
        checkpoint.parallel_joins.size() > kMaxLoopFrames ||
        checkpoint.scoped_data.size() > kMaxScopedDataEntries) {
        return checkpoint_error(ErrorCode::kResourceExhausted,
                                "Hybrid checkpoint exceeds structural limits");
    }
    std::size_t total_data = 0;
    for (const auto& [key, bytes] : checkpoint.scoped_data) {
        if (!key.valid()) {
            return checkpoint_error(ErrorCode::kSchemaViolation,
                                    "Hybrid checkpoint contains an invalid scoped-data key");
        }
        if (bytes.size() > kMaxScopedDataBytes - std::min(total_data, kMaxScopedDataBytes)) {
            return checkpoint_error(ErrorCode::kResourceExhausted,
                                    "Hybrid checkpoint scoped data exceeds 64 MiB");
        }
        total_data += bytes.size();
    }
    std::set<LoopAddress> loop_keys;
    for (const auto& loop : checkpoint.loops) {
        // Bound conversion to the signed, nanosecond steady-clock duration used by restore.
        if (loop.elapsed_ms > 1'000'000'000'000ULL)
            return checkpoint_error(
                ErrorCode::kResourceExhausted,
                "Hybrid checkpoint loop elapsed time exceeds the supported clock range");
        if (loop.node_id.empty() || !loop.items.is_array() ||
            !loop_keys.insert({loop.parent, contracts::NodeId(loop.node_id)}).second) {
            return checkpoint_error(
                ErrorCode::kSchemaViolation,
                "Hybrid checkpoint contains an invalid or duplicate loop frame");
        }
    }
    std::set<std::pair<std::string, ContextAddress>> join_keys;
    for (const auto& join : checkpoint.parallel_joins) {
        std::set<std::string> branches(join.arrived_branch_ids.begin(),
                                       join.arrived_branch_ids.end());
        if (join.group_id.empty() || branches.size() != join.arrived_branch_ids.size() ||
            !join_keys.emplace(join.group_id, join.parent).second) {
            return checkpoint_error(ErrorCode::kSchemaViolation,
                                    "Hybrid checkpoint contains an invalid parallel join state");
        }
    }
    return Status::Ok();
}

}  // namespace

std::string hybrid_version_lock_digest(const compiler::ExecutionPlan& plan) {
    const auto attributes =
        versioning::make_version_locks(plan).to_snapshot_attributes("version_lock");
    hashing::HashBuilder builder;
    builder.update("openocean.hybrid_version_lock.v1");
    for (const auto& [key, value] : attributes) {
        builder.update_canonical_u64(key.size());
        builder.update(key);
        builder.update_canonical_u64(value.size());
        builder.update(value);
    }
    return builder.finalize().to_hex();
}

Result<std::string> serialize_hybrid_checkpoint(
    const HybridExecutionCheckpoint& checkpoint) noexcept {
    try {
        auto normalized = checkpoint;
        std::sort(normalized.succeeded_nodes.begin(), normalized.succeeded_nodes.end());
        normalized.succeeded_nodes.erase(
            std::unique(normalized.succeeded_nodes.begin(), normalized.succeeded_nodes.end()),
            normalized.succeeded_nodes.end());
        std::sort(normalized.handled_failure_nodes.begin(), normalized.handled_failure_nodes.end());
        normalized.handled_failure_nodes.erase(std::unique(normalized.handled_failure_nodes.begin(),
                                                           normalized.handled_failure_nodes.end()),
                                               normalized.handled_failure_nodes.end());
        for (auto& join : normalized.parallel_joins) {
            std::sort(join.arrived_branch_ids.begin(), join.arrived_branch_ids.end());
        }
        std::sort(normalized.parallel_joins.begin(), normalized.parallel_joins.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return std::tie(lhs.group_id, lhs.parent) <
                             std::tie(rhs.group_id, rhs.parent);
                  });
        const auto validation = validate_checkpoint(normalized);
        if (!validation.ok()) return Result<std::string>::Error(validation);
        auto json = payload_json(normalized);
        json["payload_digest"] = digest_json(json);
        const auto text = json.dump(2);
        if (text.size() > kMaxCheckpointBytes) {
            return Result<std::string>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint exceeds 128 MiB"));
        }
        return Result<std::string>::Ok(text);
    } catch (const std::exception& error) {
        return Result<std::string>::Error(checkpoint_error(
            ErrorCode::kInternal,
            std::string("Unable to serialize hybrid checkpoint: ") + error.what()));
    }
}

Result<HybridExecutionCheckpoint> parse_hybrid_checkpoint(std::string_view json_text) noexcept {
    try {
        if (json_text.empty() || json_text.size() > kMaxCheckpointBytes) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint is empty or oversized"));
        }
        auto json = io::parse_json_or_throw(json_text, {.max_bytes = kMaxCheckpointBytes});
        if (!json.is_object()) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kSchemaViolation, "Hybrid checkpoint root must be an object"));
        }
        if (json.value("format", "") != kHybridCheckpointFormat || !json.contains("version") ||
            json.at("version") != kHybridCheckpointVersion)
            return Result<HybridExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kPluginVersionMismatch,
                                 "Unsupported hybrid checkpoint format or version"));
        const auto claimed_digest = json.value("payload_digest", "");
        json.erase("payload_digest");
        if (claimed_digest.empty() || claimed_digest != digest_json(json)) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kCacheCorrupt, "Hybrid checkpoint payload digest does not match"));
        }

        HybridExecutionCheckpoint checkpoint;
        checkpoint.format = json.value("format", "");
        checkpoint.version = json.value("version", std::uint32_t{0});
        checkpoint.context_schema_version = json.value("context_schema_version", std::uint32_t{0});
        checkpoint.source_run_id = json.value("source_run_id", "");
        checkpoint.plan_id = json.value("plan_id", "");
        checkpoint.plan_digest = json.value("plan_digest", "");
        checkpoint.blueprint_digest = json.value("blueprint_digest", "");
        checkpoint.version_lock_digest = json.value("version_lock_digest", "");
        checkpoint.next_sequence = json.value("next_sequence", std::uint64_t{0});
        checkpoint.next_activation_sequence =
            json.value("next_activation_sequence", std::uint64_t{0});
        checkpoint.processed_tokens = json.value("processed_tokens", std::uint64_t{0});
        checkpoint.nested_recovery = json.at("nested_recovery").get<bool>();
        checkpoint.succeeded_nodes = json.value("succeeded_nodes", std::vector<std::string>{});
        checkpoint.handled_failure_nodes =
            json.value("handled_failure_nodes", std::vector<std::string>{});
        checkpoint.payload_digest = claimed_digest;
        checkpoint.language_checkpoint_json = json.value("language_checkpoint_json", "");
        if (json.contains("pending_call") && !json.at("pending_call").is_null()) {
            auto token = token_from_json(json.at("pending_call"));
            if (!token.ok()) return Result<HybridExecutionCheckpoint>::Error(token.status());
            checkpoint.pending_call = std::move(token).value();
        }
        if (!checkpoint.language_checkpoint_json.empty() && !checkpoint.pending_call)
            return Result<HybridExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kSchemaViolation,
                                 "Nested language checkpoint requires a suspended call token"));

        const auto& tokens = json.at("pending_tokens");
        if (!tokens.is_array() || tokens.size() > 1'000'000U) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint token queue is invalid"));
        }
        checkpoint.pending_tokens.reserve(tokens.size());
        for (const auto& item : tokens) {
            auto token = token_from_json(item);
            if (!token.ok()) return Result<HybridExecutionCheckpoint>::Error(token.status());
            checkpoint.pending_tokens.push_back(std::move(token).value());
        }

        const auto& loops = json.at("loops");
        if (!loops.is_array() || loops.size() > kMaxLoopFrames) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint loop frames are invalid"));
        }
        for (const auto& item : loops) {
            auto parent = context_from_json(item.at("parent"));
            if (!parent.ok()) return Result<HybridExecutionCheckpoint>::Error(parent.status());
            checkpoint.loops.push_back({item.value("node_id", ""), std::move(parent).value(),
                                        nlohmann::json(item.at("items")),
                                        item.value("index", std::uint64_t{0}),
                                        item.value("elapsed_ms", std::uint64_t{0})});
        }

        const auto parallel_joins = json.value("parallel_joins", OrderedJson::array());
        if (!parallel_joins.is_array() || parallel_joins.size() > kMaxLoopFrames) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint parallel join states are invalid"));
        }
        for (const auto& item : parallel_joins) {
            auto parent = context_from_json(item.at("parent"));
            if (!parent.ok()) return Result<HybridExecutionCheckpoint>::Error(parent.status());
            checkpoint.parallel_joins.push_back({
                item.value("group_id", ""), std::move(parent).value(),
                item.value("arrived_branch_ids", std::vector<std::string>{})});
        }

        const auto& data = json.at("scoped_data");
        if (!data.is_array() || data.size() > kMaxScopedDataEntries) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint scoped data is invalid"));
        }
        for (const auto& item : data) {
            const auto key = nlohmann::json(item.at("address")).get<DataAddress>();
            auto bytes = wire::base64_decode(item.value("base64", ""));
            if (!bytes.ok()) return Result<HybridExecutionCheckpoint>::Error(bytes.status());
            if (bytes.value().size() != item.value("bytes", std::size_t{0}) ||
                !checkpoint.scoped_data.emplace(key, std::move(bytes).value()).second) {
                return Result<HybridExecutionCheckpoint>::Error(
                    checkpoint_error(ErrorCode::kSchemaViolation,
                                     "Hybrid checkpoint scoped-data length or key is invalid"));
            }
        }
        const auto validation = validate_checkpoint(checkpoint);
        if (!validation.ok()) return Result<HybridExecutionCheckpoint>::Error(validation);
        return Result<HybridExecutionCheckpoint>::Ok(std::move(checkpoint));
    } catch (const std::exception& error) {
        return Result<HybridExecutionCheckpoint>::Error(
            checkpoint_error(ErrorCode::kJsonSyntax,
                             std::string("Invalid hybrid checkpoint JSON: ") + error.what()));
    }
}

Status write_hybrid_checkpoint(const std::filesystem::path& path,
                               const HybridExecutionCheckpoint& checkpoint) noexcept {
    if (path.empty() || path.filename().empty()) {
        return checkpoint_error(ErrorCode::kInvalidArgument,
                                "Hybrid checkpoint path must include a file name");
    }
    auto serialized = serialize_hybrid_checkpoint(checkpoint);
    if (!serialized.ok()) return serialized.status();
    resource::AtomicFileWriter writer(path);
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(serialized.value().data(), serialized.value().size());
    if (!status.ok()) return status;
    return writer.commit();
}

Result<HybridExecutionCheckpoint> read_hybrid_checkpoint(
    const std::filesystem::path& path) noexcept {
    try {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) {
            return Result<HybridExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kFileNotFound, "Hybrid checkpoint file is missing"));
        }
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size == 0 || size > kMaxCheckpointBytes) {
            return Result<HybridExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kResourceExhausted,
                                 "Hybrid checkpoint file is empty, unreadable, or oversized"));
        }
        auto text = io::read_text_file_bounded(path, kMaxCheckpointBytes);
        if (!text.ok()) return Result<HybridExecutionCheckpoint>::Error(text.status());
        return parse_hybrid_checkpoint(text.value());
    } catch (const std::exception& error) {
        return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
            ErrorCode::kIoError, std::string("Unable to read hybrid checkpoint: ") + error.what()));
    }
}

void to_json(nlohmann::json& json, const LanguageFrameSource& source) {
    json = {{"asset_id", source.asset_id},
            {"display_path", source.display_path},
            {"instance", source.instance},
            {"invocation", source.invocation}};
}
void from_json(const nlohmann::json& json, LanguageFrameSource& source) {
    source.asset_id = json.at("asset_id").get<std::string>();
    source.display_path = json.at("display_path").get<std::string>();
    json.at("instance").get_to(source.instance);
    source.invocation = invocation_number(json.at("invocation"));
}

namespace {
template <class Key>
OrderedJson encode_language_bytes(const std::map<Key, std::vector<std::uint8_t>>& values) {
    OrderedJson result = OrderedJson::array();
    for (const auto& [key, bytes] : values)
        result.push_back({{"key", nlohmann::json(key)}, {"base64", wire::base64_encode(bytes)}});
    return result;
}

template <class Key>
Status decode_language_bytes(const OrderedJson& json,
                             std::map<Key, std::vector<std::uint8_t>>& values, std::size_t& total) {
    if (!json.is_array() || json.size() > kMaxScopedDataEntries)
        return checkpoint_error(ErrorCode::kResourceExhausted,
                                "Language checkpoint value map exceeds entry limit");
    for (const auto& entry : json) {
        const auto key = nlohmann::json(entry.at("key")).get<Key>();
        if (nlohmann::json(key).dump().size() > kMaxStorageKeyBytes)
            return checkpoint_error(ErrorCode::kSchemaViolation,
                                    "Language checkpoint value key is invalid");
        auto bytes = wire::base64_decode(entry.at("base64").get<std::string>());
        if (!bytes.ok()) return bytes.status();
        if (bytes.value().size() > kMaxScopedDataBytes - std::min(total, kMaxScopedDataBytes))
            return checkpoint_error(ErrorCode::kResourceExhausted,
                                    "Language checkpoint values exceed 64 MiB");
        total += bytes.value().size();
        if (!values.emplace(key, std::move(bytes).value()).second)
            return checkpoint_error(ErrorCode::kSchemaViolation,
                                    "Language checkpoint contains duplicate value keys");
    }
    return Status::Ok();
}

std::string language_checkpoint_digest(const OrderedJson& json) {
    auto digest = identity::fingerprint_value("openocean.language_checkpoint.v2", json);
    if (!digest.ok()) throw std::invalid_argument(digest.status().message());
    return digest.value().to_hex();
}
}  // namespace

Result<std::string> serialize_language_checkpoint(
    const LanguageExecutionCheckpoint& checkpoint) noexcept {
    try {
        OrderedJson json{{"format", checkpoint.format},
                         {"version", checkpoint.version},
                         {"source_run_id", checkpoint.source_run_id},
                         {"program_identity", checkpoint.program_identity},
                         {"program_digest", checkpoint.program_digest},
                         {"frames", OrderedJson::array()},
                         {"owned_node_ids", checkpoint.owned_node_ids},
                         {"owned_frame_sources", nlohmann::json(checkpoint.owned_frame_sources)},
                         {"scoped_data", encode_language_bytes(checkpoint.scoped_data)},
                         {"pending_state", encode_language_bytes(checkpoint.pending_state)},
                         {"committed_state", encode_language_bytes(checkpoint.committed_state)},
                         {"invocation_counters", nlohmann::json(checkpoint.invocation_counters)}};
        for (const auto& frame : checkpoint.frames)
            json["frames"].push_back(
                {{"asset_id", frame.asset_id},
                 {"asset_digest", frame.asset_digest},
                 {"frame_id", frame.frame_id},
                 {"call_site_path", frame.call_site_path},
                 {"instance_key", nlohmann::json(frame.instance_key)},
                 {"invocation", frame.invocation},
                 {"next_node", frame.next_node},
                 {"finished", frame.finished},
                 {"completed_with_recovery", frame.completed_with_recovery},
                 {"waiting_node_id", frame.waiting_node_id},
                 {"inputs", encode_language_bytes(frame.inputs)},
                 {"outputs", encode_language_bytes(frame.outputs)},
                 {"hybrid_checkpoint_json", frame.hybrid_checkpoint_json},
                 {"owned_node_begin", frame.owned_node_begin},
                 {"previous_state", encode_language_bytes(frame.previous_state)},
                 {"absent_state", nlohmann::json(frame.absent_state)}});
        json["payload_digest"] = language_checkpoint_digest(json);
        auto text = json.dump();
        auto validation = parse_language_checkpoint(text);
        if (!validation.ok()) return Result<std::string>::Error(validation.status());
        return Result<std::string>::Ok(std::move(text));
    } catch (const std::exception& error) {
        return Result<std::string>::Error(
            checkpoint_error(ErrorCode::kSchemaViolation, error.what()));
    }
}

Result<LanguageExecutionCheckpoint> parse_language_checkpoint(std::string_view text) noexcept {
    try {
        if (text.empty() || text.size() > kMaxCheckpointBytes)
            return Result<LanguageExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Language checkpoint is empty or exceeds 128 MiB"));
        auto json = io::parse_json_or_throw(text, {.max_bytes = kMaxCheckpointBytes});
        if (json.at("format") != "openocean.language_execution_checkpoint" ||
            json.at("version") != kLanguageCheckpointVersion)
            return Result<LanguageExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kPluginVersionMismatch,
                                 "Unsupported language checkpoint format or version"));
        const auto claimed = json.at("payload_digest").get<std::string>();
        json.erase("payload_digest");
        if (claimed != language_checkpoint_digest(json))
            return Result<LanguageExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kCacheCorrupt, "Language checkpoint digest mismatch"));
        LanguageExecutionCheckpoint result;
        result.payload_digest = claimed;
        result.source_run_id = json.at("source_run_id").get<std::string>();
        result.program_identity = json.at("program_identity").get<std::string>();
        result.program_digest = json.at("program_digest").get<std::string>();
        if (result.source_run_id.empty() || result.program_identity.empty())
            return Result<LanguageExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kSchemaViolation, "Language checkpoint identity is incomplete"));
        const auto& frames = json.at("frames");
        if (!frames.is_array() || frames.empty() || frames.size() > 64)
            return Result<LanguageExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Language checkpoint frame depth is invalid"));
        result.owned_node_ids = json.at("owned_node_ids").get<std::vector<std::string>>();
        result.owned_frame_sources = nlohmann::json(json.at("owned_frame_sources"))
                                         .get<std::map<std::string, LanguageFrameSource>>();
        if (result.owned_frame_sources.size() > 65536)
            return Result<LanguageExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kResourceExhausted,
                                 "Language checkpoint frame source table exceeds entry limit"));
        const std::set<std::string> owned_nodes(result.owned_node_ids.begin(),
                                                result.owned_node_ids.end());
        if (owned_nodes.size() != result.owned_node_ids.size() || owned_nodes.size() > 65536 ||
            std::any_of(owned_nodes.begin(), owned_nodes.end(), [](const auto& key) {
                return key.empty() || key.size() > kMaxStorageKeyBytes;
            }))
            return Result<LanguageExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kSchemaViolation, "Language checkpoint owned node ledger is invalid"));
        std::size_t total = 0;
        std::set<std::string> frame_ids;
        for (const auto& entry : frames) {
            LanguageFrameCheckpoint frame;
            frame.asset_id = entry.at("asset_id").get<std::string>();
            frame.asset_digest = entry.at("asset_digest").get<std::string>();
            frame.frame_id = entry.at("frame_id").get<std::string>();
            frame.call_site_path = entry.at("call_site_path").get<std::string>();
            nlohmann::json(entry.at("instance_key")).get_to(frame.instance_key);
            frame.invocation = invocation_number(entry.at("invocation"));
            frame.next_node = entry.at("next_node").get<std::uint64_t>();
            frame.finished = entry.at("finished").get<bool>();
            frame.completed_with_recovery = entry.at("completed_with_recovery").get<bool>();
            frame.waiting_node_id = entry.at("waiting_node_id").get<std::string>();
            frame.hybrid_checkpoint_json = entry.at("hybrid_checkpoint_json").get<std::string>();
            if (frame.asset_id.empty() || frame.asset_digest.empty() || frame.frame_id.empty() ||
                frame.call_site_path.empty() || frame.instance_key.segments().size() < 2 ||
                !frame_ids.insert(frame.frame_id).second)
                return Result<LanguageExecutionCheckpoint>::Error(checkpoint_error(
                    ErrorCode::kSchemaViolation,
                    "Language checkpoint frame identity is invalid or duplicated"));
            auto status = decode_language_bytes(entry.at("inputs"), frame.inputs, total);
            if (!status.ok()) return Result<LanguageExecutionCheckpoint>::Error(status);
            status = decode_language_bytes(entry.at("outputs"), frame.outputs, total);
            if (!status.ok()) return Result<LanguageExecutionCheckpoint>::Error(status);
            frame.owned_node_begin = entry.at("owned_node_begin").get<std::uint64_t>();
            frame.absent_state =
                nlohmann::json(entry.at("absent_state")).get<std::vector<StateAddress>>();
            status = decode_language_bytes(entry.at("previous_state"), frame.previous_state, total);
            if (!status.ok()) return Result<LanguageExecutionCheckpoint>::Error(status);
            const std::set<StateAddress> absent(frame.absent_state.begin(),
                                                frame.absent_state.end());
            if (frame.owned_node_begin > result.owned_node_ids.size() ||
                absent.size() != frame.absent_state.size() ||
                absent.size() > kMaxScopedDataEntries ||
                std::any_of(absent.begin(), absent.end(), [&](const auto& key) {
                    return key.run_id.empty() || key.state_id.empty() ||
                           frame.previous_state.contains(key);
                }))
                return Result<LanguageExecutionCheckpoint>::Error(
                    checkpoint_error(ErrorCode::kSchemaViolation,
                                     "Language checkpoint rollback journal is invalid"));
            result.frames.push_back(std::move(frame));
        }
        const auto data_status =
            decode_language_bytes(json.at("scoped_data"), result.scoped_data, total);
        if (!data_status.ok()) return Result<LanguageExecutionCheckpoint>::Error(data_status);
        for (auto [name, destination] : {std::pair{"pending_state", &result.pending_state},
                                         std::pair{"committed_state", &result.committed_state}}) {
            const auto status = decode_language_bytes(json.at(name), *destination, total);
            if (!status.ok()) return Result<LanguageExecutionCheckpoint>::Error(status);
        }
        const auto& counters = json.at("invocation_counters");
        if (!counters.is_array())
            throw std::invalid_argument("checkpoint counters must be records");
        for (const auto& entry : counters) {
            if (!entry.is_array() || entry.size() != 2)
                throw std::invalid_argument("checkpoint counter record must be [address, value]");
            auto address = nlohmann::json(entry.at(0)).get<StateAddress>();
            if (address.state_id.value() != "invocation" ||
                !result.invocation_counters
                     .emplace(std::move(address), invocation_number(entry.at(1)))
                     .second)
                throw std::invalid_argument(
                    "checkpoint invocation address is invalid or duplicate");
        }
        if (result.invocation_counters.size() > kMaxScopedDataEntries)
            return Result<LanguageExecutionCheckpoint>::Error(
                checkpoint_error(ErrorCode::kResourceExhausted,
                                 "Language checkpoint invocation counter map is oversized"));
        return Result<LanguageExecutionCheckpoint>::Ok(std::move(result));
    } catch (const std::exception& error) {
        return Result<LanguageExecutionCheckpoint>::Error(
            checkpoint_error(ErrorCode::kSchemaViolation, error.what()));
    }
}

}  // namespace openocean::runtime
