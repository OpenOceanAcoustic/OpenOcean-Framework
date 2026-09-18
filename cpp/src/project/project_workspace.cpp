#include "openocean/project/project_workspace.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <utility>

#include "openocean/cache/fingerprint.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

namespace openocean::project {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

class AssetSnapshot {
public:
    AssetSnapshot() = default;
    AssetSnapshot(BlueprintAsset value)
        : value_(std::make_shared<BlueprintAsset>(std::move(value))) {}
    AssetSnapshot(const std::optional<BlueprintAsset>& value) {
        if (value) value_ = std::make_shared<BlueprintAsset>(*value);
    }
    bool has_value() const noexcept { return bool(value_); }
    const BlueprintAsset& value() const { return *value_; }
    BlueprintAsset& value() {
        if (!value_.unique()) value_ = std::make_shared<BlueprintAsset>(*value_);
        return *value_;
    }
    const BlueprintAsset* operator->() const { return &value(); }
    BlueprintAsset* operator->() { return &value(); }
    const BlueprintAsset& operator*() const { return value(); }
    BlueprintAsset& operator*() { return value(); }

private:
    std::shared_ptr<BlueprintAsset> value_;
};

struct AssetState {
    AssetSnapshot asset;
    std::string relative_path;
    bool deleted = false;
};

struct DurableRecord {
    TransactionRecord summary;
    std::vector<std::pair<AssetId, AssetState>> before;
    std::vector<std::pair<AssetId, AssetState>> after;
};

[[nodiscard]] Status workspace_error(ErrorCode code, std::string message, std::string field,
                                     std::string suggestion) {
    return Status::Error(code, std::move(message), "project.workspace", {}, {}, std::move(field),
                         std::move(suggestion));
}

[[nodiscard]] bool safe_asset_path(const fs::path& path) {
    if (path.empty() || path.is_absolute() || path.has_root_name() ||
        path.generic_string().find('\0') != std::string::npos || path.lexically_normal() != path)
        return false;
    auto it = path.begin();
    if (it == path.end() || it->generic_string() != "Assets") return false;
    ++it;
    if (it == path.end() || it->generic_string() != "Blueprints") return false;
    for (const auto& part : path)
        if (part == "." || part == "..") return false;
    return path.filename().string().ends_with(".oobp.json");
}

[[nodiscard]] Status atomic_write(const fs::path& path, std::string_view text) {
    resource::AtomicFileWriter writer(path.string());
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(text.data(), text.size());
    if (!status.ok()) return status;
    return writer.commit();
}

[[nodiscard]] Json state_json(const AssetState& state) {
    return Json{{"asset", state.asset.has_value() ? state.asset->to_json_value() : Json(nullptr)},
                {"relative_path", state.relative_path},
                {"deleted", state.deleted}};
}

[[nodiscard]] Json states_json(const std::vector<std::pair<AssetId, AssetState>>& states) {
    Json out = Json::array();
    for (const auto& [asset_id, state] : states) {
        out.push_back(Json{{"asset_id", asset_id.value()}, {"state", state_json(state)}});
    }
    return out;
}

[[nodiscard]] std::string relation_text(TransactionRelation relation) {
    switch (relation) {
        case TransactionRelation::kNormal:
            return "normal";
        case TransactionRelation::kUndo:
            return "undo";
        case TransactionRelation::kRedo:
            return "redo";
        case TransactionRelation::kRecovery:
            return "recovery";
    }
    return "normal";
}

[[nodiscard]] TransactionRelation relation_from_text(std::string_view text) {
    if (text == "undo") return TransactionRelation::kUndo;
    if (text == "redo") return TransactionRelation::kRedo;
    if (text == "recovery") return TransactionRelation::kRecovery;
    return TransactionRelation::kNormal;
}

[[nodiscard]] Json record_json(const DurableRecord& record, std::string_view state,
                               bool include_hash) {
    Json affected = Json::array();
    for (const auto& asset_id : record.summary.affected_assets)
        affected.push_back(asset_id.value());
    Json out{{"format", "openocean.blueprint_transaction"},
             {"format_version", 1},
             {"state", state},
             {"transaction_id", record.summary.transaction_id.value()},
             {"sequence", record.summary.sequence},
             {"author", record.summary.author},
             {"timestamp_utc_ms", record.summary.timestamp_utc_ms},
             {"relation", relation_text(record.summary.relation)},
             {"target_transaction_id", record.summary.target_transaction_id.has_value()
                                           ? Json(record.summary.target_transaction_id->value())
                                           : Json(nullptr)},
             {"previous_hash", record.summary.previous_hash},
             {"affected_assets", std::move(affected)},
             {"before", states_json(record.before)},
             {"after", states_json(record.after)}};
    if (include_hash) out["record_hash"] = record.summary.record_hash;
    return out;
}

[[nodiscard]] Result<std::string> calculate_record_hash(const DurableRecord& record) {
    cache::FingerprintBuilder builder;
    auto status = builder.feed_json("project_transaction", record_json(record, "committed", false));
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    auto hash = builder.finalize_checked();
    if (hash.is_error()) return Result<std::string>::Error(hash.status());
    return Result<std::string>::Ok("xxh256:" + hash.value().to_hex());
}

[[nodiscard]] Result<AssetState> parse_state(const Json& json) {
    if (!json.is_object() || !json.contains("asset") || !json.contains("relative_path") ||
        !json["relative_path"].is_string() || !json.contains("deleted") ||
        !json["deleted"].is_boolean()) {
        return Result<AssetState>::Error(
            workspace_error(ErrorCode::kSchemaViolation, "transaction asset state is malformed",
                            "journal.state", "Restore the journal from a valid backup."));
    }
    AssetState state;
    state.relative_path = json["relative_path"].get<std::string>();
    state.deleted = json["deleted"].get<bool>();
    if (!json["asset"].is_null()) {
        auto asset = BlueprintAsset::from_json_value(json["asset"]);
        if (asset.is_error()) return Result<AssetState>::Error(asset.status());
        state.asset = std::move(asset).value();
    }
    return Result<AssetState>::Ok(std::move(state));
}

[[nodiscard]] Result<std::vector<std::pair<AssetId, AssetState>>> parse_states(const Json& json) {
    if (!json.is_array())
        return Result<std::vector<std::pair<AssetId, AssetState>>>::Error(
            workspace_error(ErrorCode::kSchemaViolation, "transaction states must be an array",
                            "journal.states", "Restore the journal from a valid backup."));
    std::vector<std::pair<AssetId, AssetState>> out;
    for (const auto& item : json) {
        if (!item.is_object() || !item.contains("asset_id") || !item["asset_id"].is_string() ||
            !item.contains("state")) {
            return Result<std::vector<std::pair<AssetId, AssetState>>>::Error(
                workspace_error(ErrorCode::kSchemaViolation, "transaction state entry is malformed",
                                "journal.states", "Restore the journal from a valid backup."));
        }
        auto asset_id = AssetId::parse(item["asset_id"].get<std::string>());
        if (asset_id.is_error())
            return Result<std::vector<std::pair<AssetId, AssetState>>>::Error(asset_id.status());
        auto state = parse_state(item["state"]);
        if (state.is_error())
            return Result<std::vector<std::pair<AssetId, AssetState>>>::Error(state.status());
        out.emplace_back(std::move(asset_id).value(), std::move(state).value());
    }
    return Result<std::vector<std::pair<AssetId, AssetState>>>::Ok(std::move(out));
}

[[nodiscard]] Result<DurableRecord> parse_record(const Json& json, bool verify_hash = true) {
    if (!json.is_object() || json.value("format", "") != "openocean.blueprint_transaction" ||
        json.value("format_version", 0U) != 1U || json.value("state", "") != "committed") {
        return Result<DurableRecord>::Error(workspace_error(
            ErrorCode::kCacheCorrupt, "journal record is not a committed transaction", "journal",
            "Do not replay malformed or prepared transaction records."));
    }
    try {
        auto transaction_id = AssetId::parse(json.value("transaction_id", ""));
        if (transaction_id.is_error()) return Result<DurableRecord>::Error(transaction_id.status());
        DurableRecord record;
        record.summary.transaction_id = std::move(transaction_id).value();
        record.summary.sequence = json.at("sequence").get<std::uint64_t>();
        record.summary.author = json.at("author").get<std::string>();
        record.summary.timestamp_utc_ms = json.at("timestamp_utc_ms").get<std::int64_t>();
        record.summary.relation = relation_from_text(json.at("relation").get<std::string>());
        record.summary.previous_hash = json.at("previous_hash").get<std::string>();
        record.summary.record_hash = json.at("record_hash").get<std::string>();
        if (!json.at("target_transaction_id").is_null()) {
            auto target = AssetId::parse(json.at("target_transaction_id").get<std::string>());
            if (target.is_error()) return Result<DurableRecord>::Error(target.status());
            record.summary.target_transaction_id = std::move(target).value();
        }
        for (const auto& value : json.at("affected_assets")) {
            auto asset_id = AssetId::parse(value.get<std::string>());
            if (asset_id.is_error()) return Result<DurableRecord>::Error(asset_id.status());
            record.summary.affected_assets.push_back(std::move(asset_id).value());
        }
        auto before = parse_states(json.at("before"));
        if (before.is_error()) return Result<DurableRecord>::Error(before.status());
        record.before = std::move(before).value();
        auto after = parse_states(json.at("after"));
        if (after.is_error()) return Result<DurableRecord>::Error(after.status());
        record.after = std::move(after).value();
        auto hash = calculate_record_hash(record);
        if (hash.is_error()) return Result<DurableRecord>::Error(hash.status());
        if (verify_hash && hash.value() != record.summary.record_hash) {
            return Result<DurableRecord>::Error(workspace_error(
                ErrorCode::kCacheCorrupt, "journal record hash mismatch", "journal.record_hash",
                "Do not replay a journal whose semantic hash does not match."));
        }
        return Result<DurableRecord>::Ok(std::move(record));
    } catch (const Json::exception&) {
        return Result<DurableRecord>::Error(
            workspace_error(ErrorCode::kSchemaViolation, "journal record field type mismatch",
                            "journal", "Restore the journal from a valid backup."));
    }
}

[[nodiscard]] Result<std::string> storage_hash(const Json& value) {
    cache::FingerprintBuilder builder;
    auto status = builder.feed_json("project_recovery_storage", value);
    if (!status.ok()) return Result<std::string>::Error(status);
    auto digest = builder.finalize_checked();
    if (!digest.ok()) return Result<std::string>::Error(digest.status());
    return Result<std::string>::Ok(digest.value().to_hex());
}
[[nodiscard]] Result<Json> read_storage_object(const fs::path& path) {
    auto text = io::read_text_file_bounded(path, 64U * 1024U * 1024U);
    if (!text.ok()) return Result<Json>::Error(text.status());
    auto decoded =
        io::parse_json(text.value(), io::JsonParseOptions{.max_bytes = 64U * 1024U * 1024U});
    if (!decoded.ok()) return Result<Json>::Error(decoded.status());
    if (!decoded.value().is_object())
        return Result<Json>::Error(ErrorCode::kCacheCorrupt, "recovery object is not an object");
    return Result<Json>::Ok(decoded.value());
}
[[nodiscard]] bool storage_digest_valid(const std::string& value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

[[nodiscard]] std::string journal_filename(const TransactionRecord& record) {
    std::ostringstream out;
    out << std::setw(20) << std::setfill('0') << record.sequence << '-'
        << record.transaction_id.value() << ".ootxn.json";
    return out.str();
}

[[nodiscard]] Result<std::pair<RecoveryCandidate, BlueprintAsset>> parse_recovery_file(
    const fs::path& path) {
    auto text = io::read_text_file_bounded(path, 64U * 1024U * 1024U);
    if (!text.ok())
        return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(text.status());
    auto decoded =
        io::parse_json(text.value(), io::JsonParseOptions{.max_bytes = 64U * 1024U * 1024U});
    if (!decoded.ok())
        return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(decoded.status());
    const Json json = decoded.value();
    if (!json.is_object() || json.value("format", "") != "openocean.blueprint_autosave" ||
        json.value("format_version", 0U) != 1U || !json.contains("asset")) {
        return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(
            workspace_error(ErrorCode::kCacheCorrupt, "autosave file is malformed", "recovery",
                            "Discard the damaged recovery candidate."));
    }
    try {
        auto candidate_id = AssetId::parse(json.at("candidate_id").get<std::string>());
        if (candidate_id.is_error())
            return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(
                candidate_id.status());
        auto asset_id = AssetId::parse(json.at("asset_id").get<std::string>());
        if (asset_id.is_error())
            return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(asset_id.status());
        auto asset = BlueprintAsset::from_json_value(json.at("asset"));
        if (asset.is_error())
            return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(asset.status());
        if (asset.value().asset_id != asset_id.value()) {
            return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(workspace_error(
                ErrorCode::kCacheCorrupt, "autosave AssetId does not match embedded asset",
                "recovery.asset_id", "Discard the damaged recovery candidate."));
        }
        RecoveryCandidate candidate;
        candidate.candidate_id = std::move(candidate_id).value();
        candidate.asset_id = std::move(asset_id).value();
        candidate.sequence = json.at("sequence").get<std::uint64_t>();
        candidate.transaction_hash = json.at("transaction_hash").get<std::string>();
        candidate.path = path;
        return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Ok(
            {std::move(candidate), std::move(asset).value()});
    } catch (const Json::exception&) {
        return Result<std::pair<RecoveryCandidate, BlueprintAsset>>::Error(
            workspace_error(ErrorCode::kSchemaViolation, "autosave field type mismatch", "recovery",
                            "Discard the damaged recovery candidate."));
    }
}

}  // namespace

struct ProjectWorkspace::Impl {
    ProjectStore store;
    AssetValidator asset_validator;
    std::map<AssetId, AssetState> assets;
    std::vector<DurableRecord> records;
    std::map<AssetId, std::size_t> record_index;
    mutable std::optional<DurableRecord> loaded_record;
    void remember_record(DurableRecord record) {
        record.before.clear();
        record.after.clear();
        record_index.emplace(record.summary.transaction_id, records.size());
        records.push_back(std::move(record));
    }
    std::vector<AssetId> undo_stack;
    std::vector<AssetId> redo_stack;
    std::set<AssetId> purged_assets;
    std::set<AssetId> changed_assets;
    std::map<AssetId, std::string> snapshot_refs;
    std::uint64_t sequence = 0;
    std::string last_hash;
    std::uint64_t history_tail_sequence = 0;
    std::string history_tail_hash;
    std::string history_tail_digest;
    bool checkpoint_state_dirty = true;

    explicit Impl(ProjectStore value) : store(std::move(value)) {}

    [[nodiscard]] const DurableRecord* record(const AssetId& transaction_id) const {
        const auto found = record_index.find(transaction_id);
        if (found == record_index.end()) return nullptr;
        if (loaded_record && loaded_record->summary.transaction_id == transaction_id)
            return &*loaded_record;
        const auto path =
            store.root() / ".openocean/journal" / journal_filename(records[found->second].summary);
        auto text = io::read_text_file_bounded(path, 64U * 1024U * 1024U);
        if (!text.ok()) return nullptr;
        auto decoded =
            io::parse_json(text.value(), io::JsonParseOptions{.max_bytes = 64U * 1024U * 1024U});
        if (!decoded.ok()) return nullptr;
        auto value = parse_record(decoded.value());
        if (!value.ok() ||
            value.value().summary.record_hash != records[found->second].summary.record_hash)
            return nullptr;
        loaded_record = std::move(value).value();
        return &*loaded_record;
    }

    void apply_states(const std::vector<std::pair<AssetId, AssetState>>& states) {
        checkpoint_state_dirty = true;
        for (const auto& [asset_id, state] : states) {
            changed_assets.insert(asset_id);
            if (!state.asset.has_value())
                assets.erase(asset_id);
            else
                assets[asset_id] = state;
        }
    }

    void update_stacks(const DurableRecord& record_value) {
        if (record_value.summary.relation == TransactionRelation::kNormal ||
            record_value.summary.relation == TransactionRelation::kRecovery) {
            undo_stack.push_back(record_value.summary.transaction_id);
            redo_stack.clear();
            return;
        }
        if (!record_value.summary.target_transaction_id.has_value()) return;
        if (record_value.summary.relation == TransactionRelation::kUndo) {
            if (!undo_stack.empty() &&
                undo_stack.back() == *record_value.summary.target_transaction_id) {
                undo_stack.pop_back();
            }
            redo_stack.push_back(*record_value.summary.target_transaction_id);
        } else {
            if (!redo_stack.empty() &&
                redo_stack.back() == *record_value.summary.target_transaction_id) {
                redo_stack.pop_back();
            }
            undo_stack.push_back(*record_value.summary.target_transaction_id);
        }
    }

    void reset_checkpoint_state() {
        assets.clear();
        records.clear();
        record_index.clear();
        loaded_record.reset();
        undo_stack.clear();
        redo_stack.clear();
        purged_assets.clear();
        changed_assets.clear();
        snapshot_refs.clear();
        sequence = 0;
        last_hash.clear();
        history_tail_sequence = 0;
        history_tail_hash.clear();
        history_tail_digest.clear();
        checkpoint_state_dirty = true;
    }

    Status load_asset_references(const Json& value, const fs::path& root) {
        if (!value.contains("assets") || !value.at("assets").is_array())
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "checkpoint asset references are malformed");
        for (const auto& item : value.at("assets")) {
            auto id = AssetId::parse(item.at("asset_id").get<std::string>());
            if (!id.ok()) return id.status();
            auto digest = item.at("digest").get<std::string>();
            if (!storage_digest_valid(digest))
                return Status::Error(ErrorCode::kCacheCorrupt, "invalid asset snapshot reference");
            auto state_json_value = read_storage_object(root / (digest + ".asset.json"));
            if (!state_json_value.ok()) return state_json_value.status();
            auto computed = storage_hash(state_json_value.value());
            if (!computed.ok() || computed.value() != digest)
                return Status::Error(ErrorCode::kCacheCorrupt, "asset snapshot digest mismatch");
            auto state = parse_state(state_json_value.value());
            if (!state.ok()) return state.status();
            if (state.value().asset.has_value() && state.value().asset->asset_id != id.value())
                return Status::Error(ErrorCode::kCacheCorrupt, "asset snapshot id mismatch");
            if (!assets.emplace(id.value(), std::move(state).value()).second)
                return Status::Error(ErrorCode::kCacheCorrupt, "duplicate checkpoint asset");
            snapshot_refs.emplace(id.value(), std::move(digest));
        }
        return Status::Ok();
    }

    Status load_checkpoint_stacks(const Json& value) {
        if (!value.contains("undo") || !value.at("undo").is_array() || !value.contains("redo") ||
            !value.at("redo").is_array() || !value.contains("purged") ||
            !value.at("purged").is_array())
            return Status::Error(ErrorCode::kCacheCorrupt, "checkpoint stack state is malformed");
        for (const auto& item : value.at("undo")) {
            auto id = AssetId::parse(item.get<std::string>());
            if (!id.ok() || !record_index.contains(id.value()))
                return Status::Error(ErrorCode::kCacheCorrupt, "invalid undo reference");
            undo_stack.push_back(id.value());
        }
        for (const auto& item : value.at("redo")) {
            auto id = AssetId::parse(item.get<std::string>());
            if (!id.ok() || !record_index.contains(id.value()))
                return Status::Error(ErrorCode::kCacheCorrupt, "invalid redo reference");
            redo_stack.push_back(id.value());
        }
        for (const auto& item : value.at("purged")) {
            auto id = AssetId::parse(item.get<std::string>());
            if (!id.ok()) return id.status();
            purged_assets.insert(id.value());
        }
        return Status::Ok();
    }

    Result<bool> load_checkpoint_v2(const Json& checkpoint, const fs::path& root) {
        sequence = checkpoint.at("sequence").get<std::uint64_t>();
        last_hash = checkpoint.at("transaction_hash").get<std::string>();
        auto assets_status = load_asset_references(checkpoint, root);
        if (!assets_status.ok()) return Result<bool>::Error(assets_status);
        for (const auto& item : checkpoint.at("history")) {
            auto record_value = parse_record(item, false);
            if (!record_value.ok()) return Result<bool>::Error(record_value.status());
            if (record_value.value().summary.sequence != records.size() + 1 ||
                record_value.value().summary.previous_hash !=
                    (records.empty() ? std::string{} : records.back().summary.record_hash))
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "checkpoint history sequence mismatch");
            remember_record(std::move(record_value).value());
        }
        if (records.size() != sequence ||
            (!records.empty() && records.back().summary.record_hash != last_hash))
            return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                       "checkpoint history anchor mismatch");
        auto stacks_status = load_checkpoint_stacks(checkpoint);
        if (!stacks_status.ok()) return Result<bool>::Error(stacks_status);
        // A v2 checkpoint remains readable. Its next save emits one v3 segment
        // containing all summaries so the new segment chain is self-contained.
        checkpoint_state_dirty = true;
        return Result<bool>::Ok(true);
    }

    Result<bool> load_checkpoint_v3(const Json& checkpoint, const fs::path& root) {
        const auto checkpoint_sequence = checkpoint.at("sequence").get<std::uint64_t>();
        const auto checkpoint_hash = checkpoint.at("transaction_hash").get<std::string>();
        const auto tail_digest = checkpoint.at("history_segment_digest").get<std::string>();
        if (!storage_digest_valid(tail_digest))
            return Result<bool>::Error(ErrorCode::kCacheCorrupt, "invalid history segment digest");

        std::vector<std::pair<std::string, Json>> chain;
        std::set<std::string> visited;
        std::string digest = tail_digest;
        while (!digest.empty()) {
            if (!storage_digest_valid(digest) || !visited.insert(digest).second)
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "checkpoint history segment chain is invalid");
            if (chain.size() >= 50000)
                return Result<bool>::Error(
                    ErrorCode::kResourceExhausted,
                    "checkpoint history segment chain exceeds 50000 entries");
            auto decoded = read_storage_object(root / (digest + ".history.json"));
            if (!decoded.ok()) return Result<bool>::Error(decoded.status());
            auto actual = storage_hash(decoded.value());
            if (!actual.ok() || actual.value() != digest ||
                decoded.value().value("format", "") != "openocean.project_history_segment" ||
                decoded.value().value("format_version", 0U) != 1U)
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "project history segment identity mismatch");
            chain.emplace_back(digest, std::move(decoded).value());
            const auto& previous = chain.back().second.at("previous_segment_digest");
            if (!previous.is_string())
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "project history segment link is malformed");
            digest = previous.get<std::string>();
        }
        std::reverse(chain.begin(), chain.end());

        std::uint64_t expected_sequence = 0;
        std::string expected_hash;
        std::string expected_segment;
        for (const auto& [segment_digest, segment] : chain) {
            if (segment.at("previous_segment_digest").get<std::string>() != expected_segment ||
                segment.at("base_sequence").get<std::uint64_t>() != expected_sequence ||
                segment.at("base_transaction_hash").get<std::string>() != expected_hash ||
                !segment.at("history").is_array())
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "project history segment chain is discontinuous");
            const auto segment_sequence = segment.at("sequence").get<std::uint64_t>();
            if (segment_sequence < expected_sequence ||
                segment_sequence - expected_sequence !=
                    static_cast<std::uint64_t>(segment.at("history").size()))
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "project history segment range is invalid");
            for (const auto& item : segment.at("history")) {
                auto record_value = parse_record(item, false);
                if (!record_value.ok()) return Result<bool>::Error(record_value.status());
                if (record_value.value().summary.sequence != expected_sequence + 1 ||
                    record_value.value().summary.previous_hash != expected_hash ||
                    record_index.contains(record_value.value().summary.transaction_id))
                    return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                               "project history segment record is invalid");
                expected_sequence = record_value.value().summary.sequence;
                expected_hash = record_value.value().summary.record_hash;
                update_stacks(record_value.value());
                remember_record(std::move(record_value).value());
            }
            if (expected_sequence != segment_sequence ||
                expected_hash != segment.at("transaction_hash").get<std::string>())
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "project history segment anchor mismatch");
            expected_segment = segment_digest;
        }
        if (chain.empty() || expected_segment != tail_digest ||
            expected_sequence != checkpoint_sequence || expected_hash != checkpoint_hash)
            return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                       "checkpoint does not match its history tail");

        const auto& state = chain.back().second;
        auto assets_status = load_asset_references(state, root);
        if (!assets_status.ok()) return Result<bool>::Error(assets_status);
        sequence = expected_sequence;
        last_hash = expected_hash;
        history_tail_sequence = expected_sequence;
        history_tail_hash = expected_hash;
        history_tail_digest = tail_digest;
        checkpoint_state_dirty = false;
        return Result<bool>::Ok(true);
    }

    Result<bool> load_checkpoint_digest(const std::string& hash) try {
        const auto root = store.root() / ".openocean/checkpoints";
        if (!storage_digest_valid(hash))
            return Result<bool>::Error(ErrorCode::kCacheCorrupt, "invalid recovery anchor digest");
        auto decoded = read_storage_object(root / (hash + ".checkpoint.json"));
        if (!decoded.ok()) return Result<bool>::Error(decoded.status());
        const auto& checkpoint = decoded.value();
        auto actual = storage_hash(checkpoint);
        if (!actual.ok() || actual.value() != hash ||
            checkpoint.value("format", "") != "openocean.project_checkpoint")
            return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                       "recovery checkpoint identity mismatch");
        const auto version = checkpoint.value("format_version", 0U);
        if (version == 2U) return load_checkpoint_v2(checkpoint, root);
        if (version == 3U) return load_checkpoint_v3(checkpoint, root);
        return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                   "unsupported project checkpoint version");
    } catch (const std::exception& error) {
        return Result<bool>::Error(ErrorCode::kCacheCorrupt, error.what());
    }

    Result<bool> load_checkpoint() try {
        const auto directory = store.root() / ".openocean/checkpoints";
        const auto latest = directory / "latest.json";
        std::error_code error;
        if (!fs::exists(latest, error)) {
            if (error) return Result<bool>::Error(ErrorCode::kIoError, error.message());
            return Result<bool>::Ok(false);
        }
        auto pointer = read_storage_object(latest);
        if (pointer.ok() && pointer.value().contains("format_version") &&
            (pointer.value()["format_version"] == 2 || pointer.value()["format_version"] == 3) &&
            pointer.value().contains("digest") && pointer.value()["digest"].is_string()) {
            auto current = load_checkpoint_digest(pointer.value()["digest"].get<std::string>());
            if (current.ok()) return current;
        }
        reset_checkpoint_state();
        // Only a damaged recovery anchor takes this path. Canonical assets and
        // original journals are never deleted or rewritten during fallback.
        std::vector<std::pair<std::uint64_t, std::string>> candidates;
        std::size_t examined = 0;
        for (fs::directory_iterator it(directory, error), end; !error && it != end;
             it.increment(error)) {
            const auto name = it->path().filename().string();
            constexpr std::string_view suffix = ".checkpoint.json";
            if (!name.ends_with(suffix)) continue;
            const auto hash = name.substr(0, name.size() - suffix.size());
            if (!storage_digest_valid(hash)) continue;
            if (++examined > 50000)
                return Result<bool>::Error(
                    ErrorCode::kResourceExhausted,
                    "checkpoint fallback exceeds 50000 candidates; repair the recovery anchor");
            auto candidate = read_storage_object(it->path());
            if (!candidate.ok() || !candidate.value().contains("sequence") ||
                !candidate.value()["sequence"].is_number_unsigned())
                continue;
            candidates.emplace_back(candidate.value()["sequence"].get<std::uint64_t>(), hash);
        }
        if (error) return Result<bool>::Error(ErrorCode::kIoError, error.message());
        std::sort(candidates.rbegin(), candidates.rend());
        for (const auto& [candidate_sequence, hash] : candidates) {
            (void)candidate_sequence;
            auto recovered = load_checkpoint_digest(hash);
            if (recovered.ok()) return recovered;
            reset_checkpoint_state();
        }
        return Result<bool>::Error(
            ErrorCode::kCacheCorrupt,
            "no complete valid recovery checkpoint; preserve journal and snapshots for repair");
    } catch (const std::exception& error) {
        reset_checkpoint_state();
        return Result<bool>::Error(ErrorCode::kCacheCorrupt, error.what());
    }

    Status publish_checkpoint() {
        auto status = store.enable_checkpoint_storage();
        if (!status.ok()) return status;
        const auto root = store.root() / ".openocean/checkpoints";
        if (!checkpoint_state_dirty && !history_tail_digest.empty()) return Status::Ok();
        if (history_tail_sequence > sequence || history_tail_sequence > records.size() ||
            (history_tail_sequence != 0 && history_tail_hash.empty()))
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "checkpoint history publication state is invalid");
        auto refs = snapshot_refs;
        Json asset_refs = Json::array();
        for (const auto& [id, state] : assets) {
            if (!refs.contains(id) || changed_assets.contains(id)) {
                auto value = state_json(state);
                auto digest = storage_hash(value);
                if (!digest.ok()) return digest.status();
                status = atomic_write(root / (digest.value() + ".asset.json"), value.dump());
                if (!status.ok()) return status;
                refs[id] = digest.value();
            }
            asset_refs.push_back(Json{{"asset_id", id.value()}, {"digest", refs.at(id)}});
        }
        Json history = Json::array();
        for (const auto& record_value : records) {
            if (record_value.summary.sequence > history_tail_sequence)
                history.push_back(record_json(record_value, "committed", true));
        }
        Json segment{{"format", "openocean.project_history_segment"},
                     {"format_version", 1},
                     {"previous_segment_digest", history_tail_digest},
                     {"base_sequence", history_tail_sequence},
                     {"base_transaction_hash", history_tail_hash},
                     {"sequence", sequence},
                     {"transaction_hash", last_hash},
                     {"history", std::move(history)},
                     {"assets", std::move(asset_refs)}};
        auto segment_digest = storage_hash(segment);
        if (!segment_digest.ok()) return segment_digest.status();
        auto segment_text = segment.dump();
        if (segment_text.size() > 64U * 1024U * 1024U)
            return Status::Error(
                ErrorCode::kResourceExhausted,
                "project history segment exceeds 64 MiB; previous anchor retained");
        const auto segment_path = root / (segment_digest.value() + ".history.json");
        status = atomic_write(segment_path, segment_text);
        if (!status.ok()) return status;
        auto persisted_segment = read_storage_object(segment_path);
        if (!persisted_segment.ok()) return persisted_segment.status();
        auto verified_segment = storage_hash(persisted_segment.value());
        if (!verified_segment.ok() || verified_segment.value() != segment_digest.value())
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "project history segment readback failed");

        Json checkpoint{{"format", "openocean.project_checkpoint"},
                        {"format_version", 3},
                        {"sequence", sequence},
                        {"transaction_hash", last_hash},
                        {"history_segment_digest", segment_digest.value()}};
        auto digest = storage_hash(checkpoint);
        if (!digest.ok()) return digest.status();
        auto text = checkpoint.dump();
        if (text.size() > 64U * 1024U * 1024U)
            return Status::Error(ErrorCode::kResourceExhausted,
                                 "recovery checkpoint exceeds 64 MiB; previous anchor retained");
        const auto path = root / (digest.value() + ".checkpoint.json");
        status = atomic_write(path, text);
        if (!status.ok()) return status;
        auto persisted = read_storage_object(path);
        if (!persisted.ok()) return persisted.status();
        auto verified = storage_hash(persisted.value());
        if (!verified.ok() || verified.value() != digest.value())
            return Status::Error(ErrorCode::kCacheCorrupt, "checkpoint readback failed");
        status = atomic_write(root / "latest.json",
                              Json{{"digest", digest.value()}, {"format_version", 3}}.dump());
        if (status.ok()) {
            snapshot_refs = std::move(refs);
            changed_assets.clear();
            history_tail_sequence = sequence;
            history_tail_hash = last_hash;
            history_tail_digest = segment_digest.value();
            checkpoint_state_dirty = false;
        }
        return status;
    }

    [[nodiscard]] Result<TransactionResult> commit(DurableRecord record_value) {
        if (asset_validator) {
            for (const auto& [asset_id, state] : record_value.after) {
                (void)asset_id;
                if (state.deleted || !state.asset.has_value()) continue;
                const auto valid = asset_validator(*state.asset);
                if (!valid.ok()) return Result<TransactionResult>::Error(valid);
            }
        }
        record_value.summary.sequence = sequence + 1U;
        record_value.summary.previous_hash = last_hash;
        record_value.summary.timestamp_utc_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();
        auto hash = calculate_record_hash(record_value);
        if (hash.is_error()) return Result<TransactionResult>::Error(hash.status());
        record_value.summary.record_hash = std::move(hash).value();
        const auto path =
            store.root() / ".openocean/journal" / journal_filename(record_value.summary);
        auto status = atomic_write(path, record_json(record_value, "prepared", true).dump());
        if (!status.ok()) return Result<TransactionResult>::Error(std::move(status));
        status = atomic_write(path, record_json(record_value, "committed", true).dump());
        if (!status.ok()) return Result<TransactionResult>::Error(std::move(status));

        apply_states(record_value.after);
        sequence = record_value.summary.sequence;
        last_hash = record_value.summary.record_hash;
        update_stacks(record_value);
        auto result = TransactionResult{
            .transaction_id = record_value.summary.transaction_id,
            .sequence = record_value.summary.sequence,
            .record_hash = record_value.summary.record_hash,
            .affected_assets = record_value.summary.affected_assets,
        };
        remember_record(std::move(record_value));
        return Result<TransactionResult>::Ok(std::move(result));
    }
};

ProjectWorkspace::ProjectWorkspace(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
ProjectWorkspace::~ProjectWorkspace() = default;
void ProjectWorkspace::set_asset_validator(AssetValidator validator) {
    impl_->asset_validator = std::move(validator);
}
ProjectWorkspace::ProjectWorkspace(ProjectWorkspace&&) noexcept = default;
ProjectWorkspace& ProjectWorkspace::operator=(ProjectWorkspace&&) noexcept = default;

Result<ProjectWorkspace> ProjectWorkspace::open(const fs::path& root, ProjectOpenMode mode) {
    auto store = ProjectStore::open_for_workspace(root, mode, false);
    if (!store.ok()) return Result<ProjectWorkspace>::Error(store.status());
    return open(std::move(store).value());
}

Result<ProjectWorkspace> ProjectWorkspace::open(ProjectStore store) {
    auto impl = std::make_unique<Impl>(std::move(store));
    auto recovered = impl->load_checkpoint();
    if (!recovered.ok()) return Result<ProjectWorkspace>::Error(recovered.status());
    if (!recovered.value())
        for (const auto& [asset_id, entry] : impl->store.registry().entries()) {
            if (entry.deleted) continue;
            auto asset = impl->store.load_asset(asset_id);
            if (asset.is_error()) return Result<ProjectWorkspace>::Error(asset.status());
            impl->assets.emplace(asset_id, AssetState{
                                               .asset = std::move(asset).value(),
                                               .relative_path = entry.relative_path,
                                               .deleted = false,
                                           });
        }

    std::vector<fs::path> journal_paths;
    std::error_code ec;
    const auto journal_root = impl->store.root() / ".openocean/journal";
    std::ostringstream replay_boundary;
    replay_boundary << std::setw(20) << std::setfill('0') << impl->sequence << '~';
    for (fs::directory_iterator it(journal_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().filename().string().ends_with(".ootxn.json")) {
            if (recovered.value() && it->path().filename().string() < replay_boundary.str())
                continue;
            journal_paths.push_back(it->path());
        }
    }
    if (ec)
        return Result<ProjectWorkspace>::Error(workspace_error(
            ErrorCode::kIoError, "unable to scan project transaction journal", "journal",
            "Repair filesystem permissions before opening the project."));
    std::sort(journal_paths.begin(), journal_paths.end());
    for (const auto& path : journal_paths) {
        auto text = io::read_text_file_bounded(path, 64U * 1024U * 1024U);
        if (!text.ok()) return Result<ProjectWorkspace>::Error(text.status());
        auto decoded =
            io::parse_json(text.value(), io::JsonParseOptions{.max_bytes = 64U * 1024U * 1024U});
        if (!decoded.ok()) return Result<ProjectWorkspace>::Error(decoded.status());
        const Json envelope = decoded.value();
        if (envelope.is_object() && envelope.value("state", "") == "prepared") {
            if (impl->store.mode() != ProjectOpenMode::kReadWrite) {
                return Result<ProjectWorkspace>::Error(workspace_error(
                    ErrorCode::kPermissionDenied,
                    "prepared journal requires the project writer lock for rollback",
                    "journal.state",
                    "Reopen the project read-write to complete deterministic recovery."));
            }
            std::error_code rollback_ec;
            auto aborted_path = path;
            aborted_path += ".aborted";
            fs::rename(path, aborted_path, rollback_ec);
            if (rollback_ec) {
                return Result<ProjectWorkspace>::Error(workspace_error(
                    ErrorCode::kIoError, "unable to roll back prepared journal record",
                    "journal.state", "Repair project directory permissions."));
            }
            continue;
        }
        auto record = parse_record(envelope);
        if (record.is_error()) return Result<ProjectWorkspace>::Error(record.status());
        if (record.value().summary.sequence != impl->sequence + 1U ||
            record.value().summary.previous_hash != impl->last_hash) {
            return Result<ProjectWorkspace>::Error(workspace_error(
                ErrorCode::kCacheCorrupt, "journal sequence or hash chain is broken", "journal",
                "Do not skip, reorder or splice transaction records."));
        }
        impl->apply_states(record.value().after);
        impl->sequence = record.value().summary.sequence;
        impl->last_hash = record.value().summary.record_hash;
        impl->update_stacks(record.value());
        impl->remember_record(std::move(record).value());
    }

    const auto purged_path = impl->store.root() / ".openocean/trash/purged.json";
    if (fs::exists(purged_path, ec)) {
        auto text = io::read_text_file_bounded(purged_path);
        if (!text.ok()) return Result<ProjectWorkspace>::Error(text.status());
        auto decoded = io::parse_json(text.value());
        if (!decoded.ok()) return Result<ProjectWorkspace>::Error(decoded.status());
        const Json value = decoded.value();
        if (!value.is_object() || value.value("format", "") != "openocean.purged_assets" ||
            value.value("format_version", 0U) != 1U || !value.contains("asset_ids") ||
            !value["asset_ids"].is_array()) {
            return Result<ProjectWorkspace>::Error(
                workspace_error(ErrorCode::kCacheCorrupt, "purged asset registry is malformed",
                                "trash", "Restore the project from a validated backup."));
        }
        for (const auto& item : value["asset_ids"]) {
            if (!item.is_string())
                return Result<ProjectWorkspace>::Error(workspace_error(
                    ErrorCode::kCacheCorrupt, "purged AssetId must be a string", "trash.asset_ids",
                    "Restore the project from a validated backup."));
            auto asset_id = AssetId::parse(item.get<std::string>());
            if (asset_id.is_error()) return Result<ProjectWorkspace>::Error(asset_id.status());
            if (impl->purged_assets.insert(std::move(asset_id).value()).second)
                impl->checkpoint_state_dirty = true;
        }
    } else if (ec) {
        return Result<ProjectWorkspace>::Error(
            workspace_error(ErrorCode::kIoError, "unable to inspect purged asset registry", "trash",
                            "Repair project directory permissions."));
    }
    return Result<ProjectWorkspace>::Ok(ProjectWorkspace(std::move(impl)));
}

Result<TransactionResult> ProjectWorkspace::apply(BlueprintTransaction transaction) {
    if (impl_->store.mode() != ProjectOpenMode::kReadWrite) {
        return Result<TransactionResult>::Error(workspace_error(
            ErrorCode::kPermissionDenied, "read-only project cannot apply transactions", "mode",
            "Open the project with its exclusive writer lock."));
    }
    if (transaction.transaction_id.empty() || transaction.author.empty() ||
        transaction.commands.empty()) {
        return Result<TransactionResult>::Error(workspace_error(
            ErrorCode::kFieldMissing, "transaction id, author and commands are required",
            "transaction", "Provide one identified non-empty transaction."));
    }
    if (transaction.expected_sequence.has_value() &&
        *transaction.expected_sequence != impl_->sequence) {
        return Result<TransactionResult>::Error(workspace_error(
            ErrorCode::kInvalidArgument, "transaction sequence conflicts with project history",
            "expected_sequence", "Reload project history and retry against the current sequence."));
    }
    if (impl_->record(transaction.transaction_id) != nullptr) {
        return Result<TransactionResult>::Error(
            workspace_error(ErrorCode::kInvalidArgument, "transaction id already exists",
                            "transaction_id", "Generate one unique UUID v4 transaction id."));
    }

    auto candidate = impl_->assets;
    std::set<AssetId> touched;
    for (auto& command : transaction.commands) {
        touched.insert(command.asset_id);
        auto found = candidate.find(command.asset_id);
        auto* stored = found == candidate.end() ? nullptr : &found->second.asset;
        auto* current_asset = stored != nullptr && stored->has_value() ? &stored->value() : nullptr;
        if (command.kind != AssetCommandKind::kCreate && command.expected_revision.has_value() &&
            found != candidate.end() && current_asset != nullptr &&
            *command.expected_revision != current_asset->document.revision) {
            return Result<TransactionResult>::Error(
                workspace_error(ErrorCode::kInvalidArgument, "asset revision conflict",
                                "commands.expected_revision",
                                "Reload the asset and retry against its current revision."));
        }
        switch (command.kind) {
            case AssetCommandKind::kCreate:
                if (found != candidate.end() || !command.asset.has_value() ||
                    command.asset->asset_id != command.asset_id ||
                    !safe_asset_path(command.relative_path)) {
                    return Result<TransactionResult>::Error(workspace_error(
                        ErrorCode::kInvalidArgument, "invalid asset create command",
                        "commands.create",
                        "Use a new AssetId, valid asset and normalized Blueprint path."));
                }
                candidate.emplace(command.asset_id,
                                  AssetState{
                                      .asset = command.asset,
                                      .relative_path = command.relative_path.generic_string(),
                                      .deleted = false,
                                  });
                break;
            case AssetCommandKind::kApplyGraphPatch: {
                if (found == candidate.end() || found->second.deleted || current_asset == nullptr) {
                    return Result<TransactionResult>::Error(workspace_error(
                        ErrorCode::kFileNotFound, "transaction asset does not exist",
                        "commands.asset_id", "Apply patches only to active project assets."));
                }
                command.patch.expected_revision = current_asset->document.revision;
                auto applied = blueprint::apply_patch(current_asset->document, command.patch);
                if (applied.is_error()) return Result<TransactionResult>::Error(applied.status());
                current_asset->document = std::move(applied).value().document;
                break;
            }
            case AssetCommandKind::kReplaceDocument:
                if (found == candidate.end() || found->second.deleted ||
                    !command.asset.has_value() || command.asset->asset_id != command.asset_id) {
                    return Result<TransactionResult>::Error(workspace_error(
                        ErrorCode::kInvalidArgument, "invalid asset replacement", "commands.asset",
                        "Replace one existing asset with the same stable AssetId."));
                }
                found->second.asset = command.asset;
                break;
            case AssetCommandKind::kRename:
                if (found == candidate.end() || found->second.deleted || current_asset == nullptr ||
                    !safe_asset_path(command.relative_path)) {
                    return Result<TransactionResult>::Error(
                        workspace_error(ErrorCode::kInvalidArgument, "invalid asset rename",
                                        "commands.relative_path",
                                        "Rename an active asset to a normalized Blueprint path."));
                }
                found->second.relative_path = command.relative_path.generic_string();
                if (!command.display_name.empty())
                    current_asset->display_name = command.display_name;
                break;
            case AssetCommandKind::kDelete:
                if (found == candidate.end() || found->second.deleted) {
                    return Result<TransactionResult>::Error(
                        workspace_error(ErrorCode::kFileNotFound, "asset cannot be deleted",
                                        "commands.asset_id", "Delete only an active asset."));
                }
                for (const auto& [other_id, state] : candidate) {
                    if (other_id == command.asset_id || state.deleted || !state.asset.has_value())
                        continue;
                    const auto depends =
                        std::any_of(state.asset->dependencies.begin(),
                                    state.asset->dependencies.end(), [&](const auto& reference) {
                                        return reference.asset_id == command.asset_id;
                                    });
                    if (depends)
                        return Result<TransactionResult>::Error(workspace_error(
                            ErrorCode::kMissingDependency, "asset is still referenced",
                            "commands.asset_id",
                            "Remove active dependent references before deleting the asset."));
                }
                found->second.deleted = true;
                break;
            case AssetCommandKind::kRestore:
                if (found == candidate.end() || !found->second.deleted) {
                    return Result<TransactionResult>::Error(workspace_error(
                        ErrorCode::kInvalidArgument, "asset is not in project trash",
                        "commands.asset_id", "Restore only a deleted asset."));
                }
                if (impl_->purged_assets.contains(command.asset_id)) {
                    return Result<TransactionResult>::Error(workspace_error(
                        ErrorCode::kFileNotFound,
                        "asset was permanently removed from project trash", "commands.asset_id",
                        "Restore the asset from an external backup."));
                }
                found->second.deleted = false;
                break;
            case AssetCommandKind::kSetMetadata:
                if (found == candidate.end() || found->second.deleted || current_asset == nullptr ||
                    command.display_name.empty()) {
                    return Result<TransactionResult>::Error(
                        workspace_error(ErrorCode::kInvalidArgument,
                                        "invalid asset metadata update", "commands.display_name",
                                        "Set a non-empty display name on an active asset."));
                }
                current_asset->display_name = command.display_name;
                break;
        }
    }

    // Local language references are derived authoring facts. Keep them in the same
    // transaction as the graph edit so deletion checks and closure compilation never
    // observe a call node without its project dependency.
    for (const auto& asset_id : touched) {
        auto state = candidate.find(asset_id);
        if (state == candidate.end() || state->second.deleted ||
            !state->second.asset.has_value())
            continue;
        auto& asset = *state->second.asset;
        std::map<AssetId, std::string> local_references;
        const auto add_reference = [&](const std::string& text) {
            if (text.empty()) return;
            auto parsed = AssetId::parse(text);
            if (!parsed.ok()) return;
            const auto target = candidate.find(parsed.value());
            if (target == candidate.end() || target->second.deleted ||
                !target->second.asset.has_value())
                return;
            local_references.emplace(parsed.value(), target->second.asset->asset_type);
        };
        for (const auto& node : asset.document.graph.nodes) {
            add_reference(node.language.target_asset_id);
            add_reference(node.language.interface_asset_id);
        }
        for (const auto& binding : asset.language.interface_bindings) {
            add_reference(binding.interface_asset_id);
            add_reference(binding.implementation_asset_id);
        }
        for (const auto& [target_id, target_type] : local_references) {
            const auto found = std::find_if(asset.dependencies.begin(), asset.dependencies.end(),
                                            [&](const auto& reference) {
                                                return reference.asset_id == target_id;
                                            });
            if (found == asset.dependencies.end()) {
                asset.dependencies.push_back(AssetReference{
                    .asset_id = target_id,
                    .expected_type = target_type,
                    .pinned_digest = std::nullopt,
                });
            }
        }
    }

    std::set<std::string> paths;
    for (const auto& [unused, state] : candidate) {
        (void)unused;
        if (state.deleted) continue;
        if (!state.asset.has_value())
            return Result<TransactionResult>::Error(
                workspace_error(ErrorCode::kInternal, "active asset has no content", "assets",
                                "Repair the project journal before continuing."));
        auto status = state.asset->validate();
        if (!status.ok()) return Result<TransactionResult>::Error(std::move(status));
        auto path = state.relative_path;
        std::transform(path.begin(), path.end(), path.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!paths.insert(path).second)
            return Result<TransactionResult>::Error(workspace_error(
                ErrorCode::kSchemaViolation, "transaction creates duplicate asset paths",
                "relative_path", "Use one case-insensitively unique path per asset."));
    }

    DurableRecord record;
    record.summary.transaction_id = transaction.transaction_id;
    record.summary.author = std::move(transaction.author);
    record.summary.relation = TransactionRelation::kNormal;
    for (const auto& asset_id : touched) {
        record.summary.affected_assets.push_back(asset_id);
        const auto before = impl_->assets.find(asset_id);
        record.before.emplace_back(asset_id,
                                   before == impl_->assets.end() ? AssetState{} : before->second);
        const auto after = candidate.find(asset_id);
        record.after.emplace_back(asset_id,
                                  after == candidate.end() ? AssetState{} : after->second);
    }
    return impl_->commit(std::move(record));
}

Result<TransactionResult> ProjectWorkspace::undo(std::string author) {
    if (impl_->undo_stack.empty())
        return Result<TransactionResult>::Error(
            workspace_error(ErrorCode::kInvalidArgument, "project history has nothing to undo",
                            "undo", "Apply a project transaction before requesting Undo."));
    const auto target_id = impl_->undo_stack.back();
    const auto* target = impl_->record(target_id);
    if (target == nullptr)
        return Result<TransactionResult>::Error(
            workspace_error(ErrorCode::kCacheCorrupt, "Undo target is missing from journal", "undo",
                            "Repair the project journal before continuing."));
    for (const auto& [asset_id, state] : target->before) {
        if (impl_->purged_assets.contains(asset_id) && state.asset.has_value() && !state.deleted) {
            return Result<TransactionResult>::Error(workspace_error(
                ErrorCode::kFileNotFound, "Undo would restore a permanently purged asset", "undo",
                "Restore the asset from an external backup instead."));
        }
    }
    auto transaction_id = AssetId::generate();
    if (transaction_id.is_error()) return Result<TransactionResult>::Error(transaction_id.status());
    DurableRecord inverse;
    inverse.summary.transaction_id = std::move(transaction_id).value();
    inverse.summary.author = std::move(author);
    inverse.summary.relation = TransactionRelation::kUndo;
    inverse.summary.target_transaction_id = target_id;
    inverse.summary.affected_assets = target->summary.affected_assets;
    inverse.before = target->after;
    inverse.after = target->before;
    return impl_->commit(std::move(inverse));
}

Result<TransactionResult> ProjectWorkspace::redo(std::string author) {
    if (impl_->redo_stack.empty())
        return Result<TransactionResult>::Error(
            workspace_error(ErrorCode::kInvalidArgument, "project history has nothing to redo",
                            "redo", "Undo one project transaction before requesting Redo."));
    const auto target_id = impl_->redo_stack.back();
    const auto* target = impl_->record(target_id);
    if (target == nullptr)
        return Result<TransactionResult>::Error(
            workspace_error(ErrorCode::kCacheCorrupt, "Redo target is missing from journal", "redo",
                            "Repair the project journal before continuing."));
    auto transaction_id = AssetId::generate();
    if (transaction_id.is_error()) return Result<TransactionResult>::Error(transaction_id.status());
    DurableRecord forward;
    forward.summary.transaction_id = std::move(transaction_id).value();
    forward.summary.author = std::move(author);
    forward.summary.relation = TransactionRelation::kRedo;
    forward.summary.target_transaction_id = target_id;
    forward.summary.affected_assets = target->summary.affected_assets;
    forward.before = target->before;
    forward.after = target->after;
    return impl_->commit(std::move(forward));
}

Status ProjectWorkspace::save_checkpoint() {
    if (impl_->store.mode() != ProjectOpenMode::kReadWrite) {
        return workspace_error(ErrorCode::kPermissionDenied,
                               "read-only project cannot create checkpoints", "mode",
                               "Open the project with its exclusive writer lock.");
    }
    for (const auto& [asset_id, state] : impl_->assets) {
        if (impl_->snapshot_refs.contains(asset_id) && !impl_->changed_assets.contains(asset_id))
            continue;
        const auto* registered = impl_->store.registry().find(asset_id);
        if (state.deleted) {
            if (registered != nullptr && !registered->deleted) {
                auto status = impl_->store.trash_asset(asset_id);
                if (!status.ok()) return status;
            }
            continue;
        }
        if (!state.asset.has_value()) continue;
        if (registered != nullptr && registered->deleted) {
            auto status = impl_->store.restore_asset(asset_id);
            if (!status.ok()) return status;
            registered = impl_->store.registry().find(asset_id);
        }
        if (registered != nullptr && registered->relative_path != state.relative_path) {
            auto status = impl_->store.rename_asset(asset_id, state.relative_path);
            if (!status.ok()) return status;
        }
        auto status = impl_->store.write_asset(*state.asset, state.relative_path);
        if (!status.ok()) return status;
    }
    auto checkpoint_status = impl_->publish_checkpoint();
    if (!checkpoint_status.ok()) return checkpoint_status;

    std::error_code ec;
    const auto autosave_root = impl_->store.root() / ".openocean/autosave";
    for (fs::directory_iterator it(autosave_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().filename().string().ends_with(".oobp.autosave")) {
            fs::remove(it->path(), ec);
            if (ec)
                return workspace_error(ErrorCode::kIoError,
                                       "unable to remove checkpointed autosave", "autosave",
                                       "Repair project directory permissions.");
        }
    }
    return ec ? workspace_error(ErrorCode::kIoError, "unable to scan autosave directory",
                                "autosave", "Repair project directory permissions.")
              : Status::Ok();
}

Result<RecoveryCandidate> ProjectWorkspace::autosave(const AssetId& asset_id) {
    if (impl_->store.mode() != ProjectOpenMode::kReadWrite) {
        return Result<RecoveryCandidate>::Error(
            workspace_error(ErrorCode::kPermissionDenied, "read-only project cannot autosave",
                            "mode", "Open the project with its exclusive writer lock."));
    }
    const auto found = impl_->assets.find(asset_id);
    const auto* stored = found == impl_->assets.end() ? nullptr : &found->second.asset;
    if (stored == nullptr || found->second.deleted || !stored->has_value()) {
        return Result<RecoveryCandidate>::Error(
            workspace_error(ErrorCode::kFileNotFound, "autosave asset does not exist", "asset_id",
                            "Autosave only an active project asset."));
    }
    auto candidate_id = AssetId::generate();
    if (candidate_id.is_error()) return Result<RecoveryCandidate>::Error(candidate_id.status());
    RecoveryCandidate candidate;
    candidate.candidate_id = std::move(candidate_id).value();
    candidate.asset_id = asset_id;
    candidate.sequence = impl_->sequence;
    candidate.transaction_hash = impl_->last_hash;
    candidate.path = impl_->store.root() / ".openocean/autosave" /
                     (candidate.candidate_id.value() + ".oobp.autosave");
    auto status =
        atomic_write(candidate.path, Json{{"format", "openocean.blueprint_autosave"},
                                          {"format_version", 1},
                                          {"candidate_id", candidate.candidate_id.value()},
                                          {"asset_id", candidate.asset_id.value()},
                                          {"sequence", candidate.sequence},
                                          {"transaction_hash", candidate.transaction_hash},
                                          {"asset", stored->value().to_json_value()}}
                                         .dump());
    if (!status.ok()) return Result<RecoveryCandidate>::Error(std::move(status));
    return Result<RecoveryCandidate>::Ok(std::move(candidate));
}

Result<std::vector<RecoveryCandidate>> ProjectWorkspace::recovery_candidates() const {
    std::vector<RecoveryCandidate> out;
    std::error_code ec;
    const auto root = impl_->store.root() / ".openocean/autosave";
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || !it->path().filename().string().ends_with(".oobp.autosave"))
            continue;
        auto parsed = parse_recovery_file(it->path());
        if (parsed.is_error())
            return Result<std::vector<RecoveryCandidate>>::Error(parsed.status());
        out.push_back(std::move(parsed).value().first);
    }
    if (ec)
        return Result<std::vector<RecoveryCandidate>>::Error(
            workspace_error(ErrorCode::kIoError, "unable to scan autosave directory", "autosave",
                            "Repair project directory permissions."));
    std::sort(out.begin(), out.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.candidate_id < rhs.candidate_id; });
    return Result<std::vector<RecoveryCandidate>>::Ok(std::move(out));
}

Result<TransactionResult> ProjectWorkspace::recover(const AssetId& candidate_id,
                                                    std::string author) {
    const auto path =
        impl_->store.root() / ".openocean/autosave" / (candidate_id.value() + ".oobp.autosave");
    auto parsed = parse_recovery_file(path);
    if (parsed.is_error()) return Result<TransactionResult>::Error(parsed.status());
    const auto& candidate = parsed.value().first;
    const auto found = impl_->assets.find(candidate.asset_id);
    if (found == impl_->assets.end() || found->second.deleted || !found->second.asset.has_value()) {
        return Result<TransactionResult>::Error(
            workspace_error(ErrorCode::kFileNotFound, "recovery target asset does not exist",
                            "asset_id", "Restore the asset before applying its autosave."));
    }
    auto transaction_id = AssetId::generate();
    if (transaction_id.is_error()) return Result<TransactionResult>::Error(transaction_id.status());
    DurableRecord record;
    record.summary.transaction_id = std::move(transaction_id).value();
    record.summary.author = std::move(author);
    record.summary.relation = TransactionRelation::kRecovery;
    record.summary.target_transaction_id = candidate_id;
    record.summary.affected_assets.push_back(candidate.asset_id);
    record.before.emplace_back(candidate.asset_id, found->second);
    auto recovered_state = found->second;
    recovered_state.asset = std::move(parsed).value().second;
    record.after.emplace_back(candidate.asset_id, std::move(recovered_state));
    return impl_->commit(std::move(record));
}

Status ProjectWorkspace::discard_recovery_candidate(const AssetId& candidate_id) {
    if (impl_->store.mode() != ProjectOpenMode::kReadWrite) {
        return workspace_error(ErrorCode::kPermissionDenied,
                               "read-only project cannot discard recovery candidates", "mode",
                               "Open the project with its exclusive writer lock.");
    }
    std::error_code ec;
    const auto path =
        impl_->store.root() / ".openocean/autosave" / (candidate_id.value() + ".oobp.autosave");
    if (!fs::remove(path, ec)) {
        return workspace_error(ec ? ErrorCode::kIoError : ErrorCode::kFileNotFound,
                               "recovery candidate could not be removed", "candidate_id",
                               "Refresh the recovery candidate list.");
    }
    return Status::Ok();
}

Result<std::size_t> ProjectWorkspace::empty_trash() {
    if (impl_->store.mode() != ProjectOpenMode::kReadWrite) {
        return Result<std::size_t>::Error(
            workspace_error(ErrorCode::kPermissionDenied, "read-only project cannot empty trash",
                            "mode", "Open the project with its exclusive writer lock."));
    }
    std::set<AssetId> candidate = impl_->purged_assets;
    std::vector<AssetId> newly_purged;
    for (const auto& [asset_id, state] : impl_->assets) {
        if (!state.deleted || candidate.contains(asset_id)) continue;
        candidate.insert(asset_id);
        newly_purged.push_back(asset_id);
    }
    if (newly_purged.empty()) return Result<std::size_t>::Ok(0U);

    Json ids = Json::array();
    for (const auto& asset_id : candidate) ids.push_back(asset_id.value());
    auto status = atomic_write(impl_->store.root() / ".openocean/trash/purged.json",
                               Json{{"format", "openocean.purged_assets"},
                                    {"format_version", 1},
                                    {"asset_ids", std::move(ids)}}
                                   .dump());
    if (!status.ok()) return Result<std::size_t>::Error(std::move(status));
    impl_->purged_assets = std::move(candidate);
    impl_->checkpoint_state_dirty = true;

    std::error_code ec;
    for (const auto& asset_id : newly_purged) {
        fs::remove_all(impl_->store.root() / ".openocean/trash" / asset_id.value(), ec);
        if (ec)
            return Result<std::size_t>::Error(workspace_error(
                ErrorCode::kIoError, "purged asset was recorded but its trash files remain",
                "trash",
                "Repair permissions and retry empty_trash; the asset cannot be restored."));
    }
    return Result<std::size_t>::Ok(newly_purged.size());
}

Result<BlueprintAsset> ProjectWorkspace::load_working_asset(const AssetId& asset_id) const {
    const auto found = impl_->assets.find(asset_id);
    const auto* stored = found == impl_->assets.end() ? nullptr : &found->second.asset;
    if (stored == nullptr || found->second.deleted || !stored->has_value()) {
        return Result<BlueprintAsset>::Error(
            workspace_error(ErrorCode::kFileNotFound, "working asset does not exist", "asset_id",
                            "Open an active AssetId from the project registry."));
    }
    return Result<BlueprintAsset>::Ok(stored->value());
}

Result<AssetRegistry> ProjectWorkspace::working_registry() const {
    AssetRegistry registry;
    for (const auto& [asset_id, state] : impl_->assets) {
        if (state.deleted || !state.asset.has_value()) continue;
        const auto& asset = *state.asset;
        AssetRegistryEntry entry;
        entry.asset_id = asset_id;
        entry.relative_path = state.relative_path;
        entry.asset_type = asset.asset_type;
        entry.document_digest = asset.document.content_digest;
        entry.revision = asset.document.revision;
        for (const auto& dependency : asset.dependencies)
            entry.dependencies.push_back(dependency.asset_id);
        auto valid = registry.insert(std::move(entry));
        if (!valid.ok()) return Result<AssetRegistry>::Error(std::move(valid));
    }
    return Result<AssetRegistry>::Ok(std::move(registry));
}

std::vector<WorkingAssetSummary> ProjectWorkspace::list_working_assets(bool include_deleted) const {
    std::vector<WorkingAssetSummary> out;
    for (const auto& [asset_id, state] : impl_->assets) {
        if (state.deleted && !include_deleted) continue;
        WorkingAssetSummary summary;
        summary.asset_id = asset_id;
        summary.relative_path = state.relative_path;
        summary.deleted = state.deleted;
        if (state.asset.has_value()) {
            summary.asset_type = state.asset->asset_type;
            summary.display_name = state.asset->display_name;
            summary.revision = state.asset->document.revision;
            summary.content_digest = state.asset->document.content_digest;
        }
        out.push_back(std::move(summary));
    }
    return out;
}

std::vector<TransactionRecord> ProjectWorkspace::history() const {
    std::vector<TransactionRecord> out;
    out.reserve(impl_->records.size());
    for (const auto& record : impl_->records) out.push_back(record.summary);
    return out;
}

UndoRedoState ProjectWorkspace::undo_redo_state() const {
    UndoRedoState state;
    state.undo_count = impl_->undo_stack.size();
    state.redo_count = impl_->redo_stack.size();
    if (!impl_->undo_stack.empty()) state.next_undo = impl_->undo_stack.back();
    if (!impl_->redo_stack.empty()) state.next_redo = impl_->redo_stack.back();
    return state;
}

std::uint64_t ProjectWorkspace::sequence() const noexcept { return impl_->sequence; }
ProjectStore& ProjectWorkspace::store() noexcept { return impl_->store; }
const ProjectStore& ProjectWorkspace::store() const noexcept { return impl_->store; }

}  // namespace openocean::project
