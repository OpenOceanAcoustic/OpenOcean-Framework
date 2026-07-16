#include "openocean/runtime/hybrid_checkpoint.hpp"

#include "openocean/cache/fingerprint.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/versioning/version_lock.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <tuple>

namespace openocean::runtime {
namespace {

using OrderedJson = nlohmann::ordered_json;

constexpr std::size_t kMaxCheckpointBytes = 128U * 1024U * 1024U;
constexpr std::size_t kMaxScopedDataBytes = 64U * 1024U * 1024U;
constexpr std::size_t kMaxScopedDataEntries = 4096;
constexpr std::size_t kMaxLoopFrames = 4096;
constexpr std::size_t kMaxStorageKeyBytes = 4096;

Status checkpoint_error(ErrorCode code, std::string message,
                        std::string field = {}) {
    return Status::Error(code, std::move(message),
                         field.empty() ? "runtime.hybrid_checkpoint" : std::move(field));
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
        result.push_back({{"kind", std::string(to_string(segment.kind))},
                          {"value", segment.value}});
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
            ErrorCode::kJsonSyntax,
            std::string("Invalid checkpoint context: ") + error.what()));
    }
}

OrderedJson token_json(const ExecutionToken& token) {
    OrderedJson json{{"activation_id", token.activation_id},
                     {"context", context_json(token.context)},
                     {"source_node_id", token.source_node_id},
                     {"source_exec_pin", token.source_exec_pin},
                     {"target_node_id", token.target_node_id},
                     {"target_exec_pin", token.target_exec_pin},
                     {"sequence", token.sequence},
                     {"priority", token.priority}};
    json["simulation_time_ns"] = token.simulation_time_ns.has_value()
        ? OrderedJson(*token.simulation_time_ns) : OrderedJson(nullptr);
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
        token.sequence = json.value("sequence", std::uint64_t{0});
        token.priority = json.value("priority", std::int32_t{0});
        if (json.contains("simulation_time_ns") && !json["simulation_time_ns"].is_null()) {
            token.simulation_time_ns = json["simulation_time_ns"].get<std::int64_t>();
        }
        if (token.activation_id.empty() || token.target_node_id.empty()) {
            return Result<ExecutionToken>::Error(checkpoint_error(
                ErrorCode::kSchemaViolation,
                "Checkpoint token requires activation_id and target_node_id"));
        }
        return Result<ExecutionToken>::Ok(std::move(token));
    } catch (const std::exception& error) {
        return Result<ExecutionToken>::Error(checkpoint_error(
            ErrorCode::kJsonSyntax,
            std::string("Invalid checkpoint token: ") + error.what()));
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
                     {"scoped_data", OrderedJson::array()},
                     {"succeeded_nodes", checkpoint.succeeded_nodes},
                     {"handled_failure_nodes", checkpoint.handled_failure_nodes}};
    for (const auto& token : checkpoint.pending_tokens) {
        json["pending_tokens"].push_back(token_json(token));
    }
    for (const auto& loop : checkpoint.loops) {
        json["loops"].push_back({{"node_id", loop.node_id},
                                  {"parent", context_json(loop.parent)},
                                  {"items_json", loop.items_json},
                                  {"index", loop.index},
                                  {"elapsed_ms", loop.elapsed_ms}});
    }
    for (const auto& [key, bytes] : checkpoint.scoped_data) {
        json["scoped_data"].push_back({{"storage_key", key},
                                        {"bytes", bytes.size()},
                                        {"base64", wire::base64_encode(bytes)}});
    }
    return json;
}

std::string digest_json(const OrderedJson& json) {
    hashing::HashBuilder builder;
    builder.update("openocean.hybrid_execution_checkpoint.v2");
    builder.update(json.dump());
    return builder.finalize().to_hex();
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
    if (checkpoint.pending_tokens.size() > 1'000'000U ||
        checkpoint.loops.size() > kMaxLoopFrames ||
        checkpoint.scoped_data.size() > kMaxScopedDataEntries) {
        return checkpoint_error(ErrorCode::kResourceExhausted,
                                "Hybrid checkpoint exceeds structural limits");
    }
    std::size_t total_data = 0;
    for (const auto& [key, bytes] : checkpoint.scoped_data) {
        if (key.empty() || key.size() > kMaxStorageKeyBytes) {
            return checkpoint_error(ErrorCode::kSchemaViolation,
                                    "Hybrid checkpoint contains an invalid scoped-data key");
        }
        if (bytes.size() > kMaxScopedDataBytes - std::min(total_data, kMaxScopedDataBytes)) {
            return checkpoint_error(ErrorCode::kResourceExhausted,
                                    "Hybrid checkpoint scoped data exceeds 64 MiB");
        }
        total_data += bytes.size();
    }
    std::set<std::string> loop_keys;
    for (const auto& loop : checkpoint.loops) {
        if (loop.node_id.empty() || !loop_keys.insert(loop.parent.canonical() + "|" + loop.node_id).second) {
            return checkpoint_error(ErrorCode::kSchemaViolation,
                                    "Hybrid checkpoint contains an invalid or duplicate loop frame");
        }
    }
    return Status::Ok();
}

}  // namespace

std::string hybrid_version_lock_digest(const compiler::ExecutionPlan& plan) {
    const auto attributes = versioning::make_version_locks(plan)
        .to_snapshot_attributes("version_lock");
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
        std::sort(normalized.handled_failure_nodes.begin(),
                  normalized.handled_failure_nodes.end());
        normalized.handled_failure_nodes.erase(
            std::unique(normalized.handled_failure_nodes.begin(),
                        normalized.handled_failure_nodes.end()),
            normalized.handled_failure_nodes.end());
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

Result<HybridExecutionCheckpoint> parse_hybrid_checkpoint(
    std::string_view json_text) noexcept {
    try {
        if (json_text.empty() || json_text.size() > kMaxCheckpointBytes) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint is empty or oversized"));
        }
        auto json = OrderedJson::parse(json_text);
        if (!json.is_object()) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kSchemaViolation, "Hybrid checkpoint root must be an object"));
        }
        const auto claimed_digest = json.value("payload_digest", "");
        json.erase("payload_digest");
        if (claimed_digest.empty() || claimed_digest != digest_json(json)) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kCacheCorrupt, "Hybrid checkpoint payload digest does not match"));
        }

        HybridExecutionCheckpoint checkpoint;
        checkpoint.format = json.value("format", "");
        checkpoint.version = json.value("version", std::uint32_t{0});
        checkpoint.context_schema_version =
            json.value("context_schema_version", std::uint32_t{0});
        checkpoint.source_run_id = json.value("source_run_id", "");
        checkpoint.plan_id = json.value("plan_id", "");
        checkpoint.plan_digest = json.value("plan_digest", "");
        checkpoint.blueprint_digest = json.value("blueprint_digest", "");
        checkpoint.version_lock_digest = json.value("version_lock_digest", "");
        checkpoint.next_sequence = json.value("next_sequence", std::uint64_t{0});
        checkpoint.next_activation_sequence =
            json.value("next_activation_sequence", std::uint64_t{0});
        checkpoint.processed_tokens = json.value("processed_tokens", std::uint64_t{0});
        checkpoint.succeeded_nodes =
            json.value("succeeded_nodes", std::vector<std::string>{});
        checkpoint.handled_failure_nodes =
            json.value("handled_failure_nodes", std::vector<std::string>{});
        checkpoint.payload_digest = claimed_digest;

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
            checkpoint.loops.push_back({item.value("node_id", ""),
                                        std::move(parent).value(),
                                        item.value("items_json", "[]"),
                                        item.value("index", std::uint64_t{0}),
                                        item.value("elapsed_ms", std::uint64_t{0})});
        }

        const auto& data = json.at("scoped_data");
        if (!data.is_array() || data.size() > kMaxScopedDataEntries) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted, "Hybrid checkpoint scoped data is invalid"));
        }
        for (const auto& item : data) {
            const auto key = item.value("storage_key", "");
            auto bytes = wire::base64_decode(item.value("base64", ""));
            if (!bytes.ok()) return Result<HybridExecutionCheckpoint>::Error(bytes.status());
            if (bytes.value().size() != item.value("bytes", std::size_t{0}) ||
                !checkpoint.scoped_data.emplace(key, std::move(bytes).value()).second) {
                return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                    ErrorCode::kSchemaViolation,
                    "Hybrid checkpoint scoped-data length or key is invalid"));
            }
        }
        const auto validation = validate_checkpoint(checkpoint);
        if (!validation.ok()) return Result<HybridExecutionCheckpoint>::Error(validation);
        return Result<HybridExecutionCheckpoint>::Ok(std::move(checkpoint));
    } catch (const std::exception& error) {
        return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
            ErrorCode::kJsonSyntax,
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
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kFileNotFound, "Hybrid checkpoint file is missing"));
        }
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size == 0 || size > kMaxCheckpointBytes) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kResourceExhausted,
                "Hybrid checkpoint file is empty, unreadable, or oversized"));
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
                ErrorCode::kIoError, "Unable to open hybrid checkpoint file"));
        }
        std::string text((std::istreambuf_iterator<char>(input)),
                         std::istreambuf_iterator<char>());
        return parse_hybrid_checkpoint(text);
    } catch (const std::exception& error) {
        return Result<HybridExecutionCheckpoint>::Error(checkpoint_error(
            ErrorCode::kIoError,
            std::string("Unable to read hybrid checkpoint: ") + error.what()));
    }
}

}  // namespace openocean::runtime
