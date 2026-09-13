#include "openocean/project/blueprint_diff.hpp"

#include "openocean/cache/fingerprint.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <string_view>

namespace openocean::project {
namespace {

using Json = nlohmann::json;

[[nodiscard]] Result<std::string> digest_json(const Json& value) {
    cache::FingerprintBuilder builder;
    auto status = builder.feed_json("blueprint_diff_value", value);
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    auto digest = builder.finalize_checked();
    if (digest.is_error()) return Result<std::string>::Error(digest.status());
    return Result<std::string>::Ok("xxh256:" + digest.value().to_hex());
}

[[nodiscard]] Status append_entry(BlueprintDiff& result,
                                  BlueprintDiffKind kind,
                                  std::string object_kind,
                                  std::string object_id,
                                  std::string field_path,
                                  const Json* before,
                                  const Json* after) {
    BlueprintDiffEntry entry;
    entry.kind = kind;
    entry.object_kind = std::move(object_kind);
    entry.object_id = std::move(object_id);
    entry.field_path = std::move(field_path);
    if (before != nullptr) {
        auto digest = digest_json(*before);
        if (digest.is_error()) return digest.status();
        entry.before_digest = std::move(digest).value();
    }
    if (after != nullptr) {
        auto digest = digest_json(*after);
        if (digest.is_error()) return digest.status();
        entry.after_digest = std::move(digest).value();
    }
    result.entries.push_back(std::move(entry));
    return Status::Ok();
}

[[nodiscard]] Status diff_json(BlueprintDiff& result,
                               std::string_view object_kind,
                               std::string_view object_id,
                               const std::string& path,
                               const Json& before,
                               const Json& after) {
    if (before == after) return Status::Ok();
    if (before.is_object() && after.is_object()) {
        std::map<std::string, std::pair<const Json*, const Json*>> fields;
        for (auto it = before.begin(); it != before.end(); ++it) fields[it.key()].first = &it.value();
        for (auto it = after.begin(); it != after.end(); ++it) fields[it.key()].second = &it.value();
        for (const auto& [key, values] : fields) {
            const auto field_path = path.empty() ? key : std::string(path).append(".").append(key);
            if (values.first == nullptr) {
                auto status = append_entry(result, BlueprintDiffKind::kAdded,
                                           std::string(object_kind), std::string(object_id),
                                           field_path, nullptr, values.second);
                if (!status.ok()) return status;
            } else if (values.second == nullptr) {
                auto status = append_entry(result, BlueprintDiffKind::kRemoved,
                                           std::string(object_kind), std::string(object_id),
                                           field_path, values.first, nullptr);
                if (!status.ok()) return status;
            } else {
                auto status = diff_json(result, object_kind, object_id, field_path,
                                        *values.first, *values.second);
                if (!status.ok()) return status;
            }
        }
        return Status::Ok();
    }
    return append_entry(result, BlueprintDiffKind::kModified,
                        std::string(object_kind), std::string(object_id), path,
                        &before, &after);
}

template <typename T>
[[nodiscard]] std::map<std::string, Json> indexed_json(const std::vector<T>& values) {
    std::map<std::string, Json> out;
    for (const auto& value : values) out.emplace(value.id, Json(value));
    return out;
}

[[nodiscard]] Status diff_index(BlueprintDiff& result,
                                std::string_view object_kind,
                                std::string_view path_prefix,
                                const std::map<std::string, Json>& before,
                                const std::map<std::string, Json>& after) {
    std::map<std::string, std::pair<const Json*, const Json*>> values;
    for (const auto& [id, value] : before) values[id].first = &value;
    for (const auto& [id, value] : after) values[id].second = &value;
    for (const auto& [id, pair] : values) {
        const auto path = std::string(path_prefix) + "." + id;
        if (pair.first == nullptr) {
            auto status = append_entry(result, BlueprintDiffKind::kAdded,
                                       std::string(object_kind), id, path, nullptr, pair.second);
            if (!status.ok()) return status;
        } else if (pair.second == nullptr) {
            auto status = append_entry(result, BlueprintDiffKind::kRemoved,
                                       std::string(object_kind), id, path, pair.first, nullptr);
            if (!status.ok()) return status;
        } else {
            auto status = diff_json(result, object_kind, id, path, *pair.first, *pair.second);
            if (!status.ok()) return status;
        }
    }
    return Status::Ok();
}

[[nodiscard]] std::map<std::string, Json> json_map(
    const std::map<std::string, Json>& input) {
    return input;
}

}  // namespace

Result<BlueprintDiff> diff_blueprints(const blueprint::BlueprintDocument& before,
                                      const blueprint::BlueprintDocument& after) {
    auto status = before.validate();
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    status = after.validate();
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));

    BlueprintDiff result;
    status = diff_index(result, "node", "graph.nodes",
                        indexed_json(before.graph.nodes), indexed_json(after.graph.nodes));
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    status = diff_index(result, "edge", "graph.edges",
                        indexed_json(before.graph.edges), indexed_json(after.graph.edges));
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    status = diff_index(result, "payload", "node_payloads",
                        json_map(before.node_payloads), json_map(after.node_payloads));
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    status = diff_index(result, "parameter", "parameters",
                        json_map(before.parameters), json_map(after.parameters));
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));

    const Json before_metadata = before.graph.metadata;
    const Json after_metadata = after.graph.metadata;
    status = diff_json(result, "metadata", before.graph.id, "graph.metadata",
                       before_metadata, after_metadata);
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));

    std::sort(result.entries.begin(), result.entries.end(),
              [](const auto& lhs, const auto& rhs) {
                  return std::tie(lhs.object_kind, lhs.object_id, lhs.field_path,
                                  lhs.before_digest, lhs.after_digest) <
                         std::tie(rhs.object_kind, rhs.object_id, rhs.field_path,
                                  rhs.before_digest, rhs.after_digest);
              });
    return Result<BlueprintDiff>::Ok(std::move(result));
}

Result<BlueprintDiff> diff_blueprint_assets(const BlueprintAsset& before,
                                            std::string_view before_path,
                                            const BlueprintAsset& after,
                                            std::string_view after_path) {
    auto status = before.validate();
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    status = after.validate();
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    auto document_diff = diff_blueprints(before.document, after.document);
    if (document_diff.is_error()) return document_diff;
    auto result = std::move(document_diff).value();

    Json before_dependencies = Json::array();
    for (const auto& dependency : before.dependencies) {
        before_dependencies.push_back(Json{{"asset_id", dependency.asset_id.value()},
                                           {"expected_type", dependency.expected_type.value_or("")},
                                           {"pinned_digest", dependency.pinned_digest.value_or("")}});
    }
    Json after_dependencies = Json::array();
    for (const auto& dependency : after.dependencies) {
        after_dependencies.push_back(Json{{"asset_id", dependency.asset_id.value()},
                                          {"expected_type", dependency.expected_type.value_or("")},
                                          {"pinned_digest", dependency.pinned_digest.value_or("")}});
    }
    const Json before_asset = Json{{"asset_id", before.asset_id.value()},
                                   {"asset_type", before.asset_type},
                                   {"display_name", before.display_name},
                                   {"relative_path", std::string(before_path)},
                                   {"dependencies", std::move(before_dependencies)}};
    const Json after_asset = Json{{"asset_id", after.asset_id.value()},
                                  {"asset_type", after.asset_type},
                                  {"display_name", after.display_name},
                                  {"relative_path", std::string(after_path)},
                                  {"dependencies", std::move(after_dependencies)}};
    status = diff_json(result, "asset", before.asset_id.value(), "asset",
                       before_asset, after_asset);
    if (!status.ok()) return Result<BlueprintDiff>::Error(std::move(status));
    std::sort(result.entries.begin(), result.entries.end(),
              [](const auto& lhs, const auto& rhs) {
                  return std::tie(lhs.object_kind, lhs.object_id, lhs.field_path,
                                  lhs.before_digest, lhs.after_digest) <
                         std::tie(rhs.object_kind, rhs.object_id, rhs.field_path,
                                  rhs.before_digest, rhs.after_digest);
              });
    return Result<BlueprintDiff>::Ok(std::move(result));
}

}  // namespace openocean::project
