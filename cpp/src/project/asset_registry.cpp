#include "openocean/project/asset_registry.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

#include "openocean/io/json.hpp"

namespace openocean::project {

namespace {

using Json = nlohmann::json;

[[nodiscard]] Status registry_error(ErrorCode code, std::string message, std::string field) {
    return Status::Error(code, std::move(message), "project.registry", {}, {}, std::move(field),
                         "Rebuild the registry from validated project assets.");
}

[[nodiscard]] std::string folded_path(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

[[nodiscard]] bool safe_relative_path(std::string_view text) {
    if (text.empty() || text.find('\0') != std::string_view::npos ||
        text.find('\\') != std::string_view::npos || text.find(':') != std::string_view::npos)
        return false;
    const std::filesystem::path path(text);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) return false;
    for (const auto& component : path) {
        if (component == ".." || component == ".") return false;
    }
    return path.lexically_normal().generic_string() == std::string(text);
}

[[nodiscard]] Json entry_json(const AssetRegistryEntry& entry) {
    Json dependencies = Json::array();
    for (const auto& dependency : entry.dependencies) dependencies.push_back(dependency.value());
    return Json{{"asset_id", entry.asset_id.value()},
                {"relative_path", entry.relative_path},
                {"asset_type", entry.asset_type},
                {"document_digest", entry.document_digest},
                {"revision", entry.revision},
                {"dependencies", std::move(dependencies)},
                {"deleted", entry.deleted}};
}

[[nodiscard]] Result<AssetRegistryEntry> parse_entry(const Json& value) {
    if (!value.is_object())
        return Result<AssetRegistryEntry>::Error(registry_error(
            ErrorCode::kTypeMismatch, "Registry entry must be an object", "entries"));
    try {
        auto id = AssetId::parse(value.value("asset_id", ""));
        if (id.is_error()) return Result<AssetRegistryEntry>::Error(id.status());
        AssetRegistryEntry entry;
        entry.asset_id = std::move(id).value();
        entry.relative_path = value.value("relative_path", "");
        entry.asset_type = value.value("asset_type", "");
        entry.document_digest = value.value("document_digest", "");
        entry.revision = value.value("revision", std::uint64_t{0});
        entry.deleted = value.value("deleted", false);
        if (!value.contains("dependencies") || !value["dependencies"].is_array())
            return Result<AssetRegistryEntry>::Error(
                registry_error(ErrorCode::kTypeMismatch, "Registry dependencies must be an array",
                               "dependencies"));
        for (const auto& item : value["dependencies"]) {
            if (!item.is_string())
                return Result<AssetRegistryEntry>::Error(registry_error(
                    ErrorCode::kTypeMismatch, "Registry dependency must be an AssetId string",
                    "dependencies"));
            auto dependency = AssetId::parse(item.get<std::string>());
            if (dependency.is_error())
                return Result<AssetRegistryEntry>::Error(dependency.status());
            entry.dependencies.push_back(std::move(dependency).value());
        }
        auto status = entry.validate();
        if (!status.ok()) return Result<AssetRegistryEntry>::Error(std::move(status));
        return Result<AssetRegistryEntry>::Ok(std::move(entry));
    } catch (const Json::exception&) {
        return Result<AssetRegistryEntry>::Error(registry_error(
            ErrorCode::kTypeMismatch, "Registry entry field type mismatch", "entries"));
    }
}

}  // namespace

Status AssetRegistryEntry::validate() const {
    if (asset_id.empty())
        return registry_error(ErrorCode::kFieldMissing, "Registry asset id is required",
                              "asset_id");
    if (!safe_relative_path(relative_path))
        return registry_error(ErrorCode::kInvalidArgument,
                              "Registry path must be normalized and project-relative",
                              "relative_path");
    if (asset_type != "blueprint" && asset_type != "workflow_blueprint" &&
        asset_type != "function_blueprint" && asset_type != "blueprint_interface") {
        return registry_error(ErrorCode::kSchemaViolation, "Unsupported registry asset type",
                              "asset_type");
    }
    if (document_digest.empty() || document_digest.find('\0') != std::string::npos)
        return registry_error(ErrorCode::kFieldMissing, "Registry document digest is required",
                              "document_digest");
    std::set<AssetId> seen;
    for (const auto& dependency : dependencies) {
        if (dependency.empty() || !seen.insert(dependency).second)
            return registry_error(ErrorCode::kSchemaViolation,
                                  "Registry contains an invalid or duplicate dependency",
                                  "dependencies");
    }
    return Status::Ok();
}

Status AssetRegistry::insert(AssetRegistryEntry entry) {
    auto status = entry.validate();
    if (!status.ok()) return status;
    if (entries_.contains(entry.asset_id))
        return registry_error(ErrorCode::kSchemaViolation, "Duplicate AssetId in registry",
                              "asset_id");
    const auto candidate_path = folded_path(entry.relative_path);
    for (const auto& [unused, existing] : entries_) {
        (void)unused;
        if (folded_path(existing.relative_path) == candidate_path)
            return registry_error(ErrorCode::kSchemaViolation,
                                  "Duplicate case-insensitive asset path in registry",
                                  "relative_path");
    }
    entries_.emplace(entry.asset_id, std::move(entry));
    return Status::Ok();
}

Status AssetRegistry::upsert(AssetRegistryEntry entry) {
    auto status = entry.validate();
    if (!status.ok()) return status;
    const auto candidate_path = folded_path(entry.relative_path);
    for (const auto& [asset_id, existing] : entries_) {
        if (asset_id != entry.asset_id && folded_path(existing.relative_path) == candidate_path)
            return registry_error(ErrorCode::kSchemaViolation,
                                  "Duplicate case-insensitive asset path in registry",
                                  "relative_path");
    }
    entries_[entry.asset_id] = std::move(entry);
    return Status::Ok();
}

Status AssetRegistry::validate() const {
    std::set<std::string> paths;
    for (const auto& [asset_id, entry] : entries_) {
        if (asset_id != entry.asset_id)
            return registry_error(ErrorCode::kCacheCorrupt, "Registry map identity mismatch",
                                  "asset_id");
        auto status = entry.validate();
        if (!status.ok()) return status;
        if (!paths.insert(folded_path(entry.relative_path)).second)
            return registry_error(ErrorCode::kSchemaViolation, "Duplicate asset path in registry",
                                  "relative_path");
        for (const auto& dependency : entry.dependencies) {
            if (dependency == asset_id)
                return registry_error(ErrorCode::kCycleDetected,
                                      "Registry asset cannot depend on itself", "dependencies");
            const auto found = entries_.find(dependency);
            if (found == entries_.end() || found->second.deleted)
                return registry_error(ErrorCode::kMissingDependency,
                                      "Registry dependency does not resolve to an active asset",
                                      "dependencies");
        }
    }
    std::map<AssetId, unsigned char> colors;
    std::function<bool(const AssetId&)> has_cycle = [&](const AssetId& asset_id) {
        auto& color = colors[asset_id];
        if (color == 1U) return true;
        if (color == 2U) return false;
        color = 1U;
        const auto* entry = find(asset_id);
        if (entry != nullptr) {
            for (const auto& dependency : entry->dependencies) {
                if (has_cycle(dependency)) return true;
            }
        }
        color = 2U;
        return false;
    };
    for (const auto& [asset_id, unused] : entries_) {
        (void)unused;
        if (has_cycle(asset_id))
            return registry_error(ErrorCode::kCycleDetected,
                                  "Registry dependency graph contains a cycle", "dependencies");
    }
    return Status::Ok();
}

const AssetRegistryEntry* AssetRegistry::find(const AssetId& asset_id) const noexcept {
    const auto found = entries_.find(asset_id);
    return found == entries_.end() ? nullptr : &found->second;
}

std::vector<AssetId> AssetRegistry::dependencies_of(const AssetId& asset_id) const {
    const auto* entry = find(asset_id);
    return entry == nullptr ? std::vector<AssetId>{} : entry->dependencies;
}

std::vector<AssetId> AssetRegistry::dependents_of(const AssetId& asset_id) const {
    std::vector<AssetId> result;
    for (const auto& [candidate, entry] : entries_) {
        if (std::find(entry.dependencies.begin(), entry.dependencies.end(), asset_id) !=
            entry.dependencies.end())
            result.push_back(candidate);
    }
    return result;
}

std::string AssetRegistry::to_json() const {
    Json entries = Json::array();
    for (const auto& [unused, entry] : entries_) {
        (void)unused;
        entries.push_back(entry_json(entry));
    }
    return Json{{"format", "openocean.asset_registry"},
                {"format_version", 1},
                {"entries", std::move(entries)}}
        .dump();
}

Result<AssetRegistry> AssetRegistry::from_json(std::string_view text) {
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) return Result<AssetRegistry>::Error(parsed.status());
    const Json value = parsed.value();
    if (!value.is_object())
        return Result<AssetRegistry>::Error(
            registry_error(ErrorCode::kJsonSyntax, "Asset registry is not valid JSON", "registry"));
    if (!value.contains("format") || !value["format"].is_string() ||
        !value.contains("format_version") || !value["format_version"].is_number_unsigned() ||
        value["format"].get<std::string>() != "openocean.asset_registry" ||
        value["format_version"].get<std::uint64_t>() != 1U || !value.contains("entries") ||
        !value["entries"].is_array()) {
        return Result<AssetRegistry>::Error(registry_error(
            ErrorCode::kSchemaViolation, "Unsupported or malformed asset registry", "registry"));
    }
    AssetRegistry registry;
    for (const auto& item : value["entries"]) {
        auto entry = parse_entry(item);
        if (entry.is_error()) return Result<AssetRegistry>::Error(entry.status());
        auto status = registry.insert(std::move(entry).value());
        if (!status.ok()) return Result<AssetRegistry>::Error(std::move(status));
    }
    auto status = registry.validate();
    if (!status.ok()) return Result<AssetRegistry>::Error(std::move(status));
    return Result<AssetRegistry>::Ok(std::move(registry));
}

}  // namespace openocean::project
