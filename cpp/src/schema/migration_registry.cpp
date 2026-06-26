#include "openocean/schema/migration_registry.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <deque>
#include <exception>
#include <limits>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>

namespace openocean {
namespace schema {

namespace {

[[nodiscard]] bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool migration_identity_valid(const SchemaMigration& migration) noexcept {
    return !migration.schema_id.empty() &&
           !migration.from_version.empty() &&
           !migration.to_version.empty() &&
           migration.from_version != migration.to_version &&
           !contains_nul(migration.schema_id) &&
           !contains_nul(migration.from_version) &&
           !contains_nul(migration.to_version) &&
           static_cast<bool>(migration.migrate);
}

[[nodiscard]] bool same_edge(const SchemaMigration& migration,
                             std::string_view schema_id,
                             std::string_view from_version,
                             std::string_view to_version) noexcept {
    return migration.schema_id == schema_id &&
           migration.from_version == from_version &&
           migration.to_version == to_version;
}

[[nodiscard]] Status migration_error(ErrorCode code,
                                     std::string message,
                                     std::string field_path,
                                     std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "schema.migration",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] std::vector<const SchemaMigration*> find_path(
    const std::vector<SchemaMigration>& migrations,
    std::string_view schema_id,
    std::string_view from_version,
    std::string_view to_version) {
    struct SearchNode {
        std::string version;
        std::vector<const SchemaMigration*> path;
    };

    std::deque<SearchNode> queue;
    std::set<std::string> visited;
    queue.push_back(SearchNode{std::string(from_version), {}});
    visited.insert(std::string(from_version));

    while (!queue.empty()) {
        auto node = std::move(queue.front());
        queue.pop_front();
        if (node.version == to_version) return node.path;

        for (const auto& migration : migrations) {
            if (migration.schema_id != schema_id || migration.from_version != node.version) continue;
            if (!visited.insert(migration.to_version).second) continue;
            auto next_path = node.path;
            next_path.push_back(&migration);
            queue.push_back(SearchNode{migration.to_version, std::move(next_path)});
        }
    }
    return {};
}

[[nodiscard]] Result<nlohmann::json> run_step_deterministically(
    const SchemaMigration& migration,
    const nlohmann::json& payload) {
    Result<nlohmann::json> first = Result<nlohmann::json>::Error(migration_error(
        ErrorCode::kUnknown, "schema migration did not run", "migration", {}));
    Result<nlohmann::json> second = Result<nlohmann::json>::Error(migration_error(
        ErrorCode::kUnknown, "schema migration did not run", "migration", {}));
    try {
        first = migration.migrate(payload);
        if (first.is_error()) return Result<nlohmann::json>::Error(first.status());
        second = migration.migrate(payload);
        if (second.is_error()) return Result<nlohmann::json>::Error(second.status());
    } catch (const std::exception& ex) {
        return Result<nlohmann::json>::Error(migration_error(
            ErrorCode::kPluginError,
            std::string("schema migration threw an exception: ") + ex.what(),
            "migration." + migration.schema_id + "." + migration.from_version + "_to_" +
                migration.to_version,
            "Catch errors inside migration functions and return Result::Error."));
    } catch (...) {
        return Result<nlohmann::json>::Error(migration_error(
            ErrorCode::kPluginError,
            "schema migration threw an unknown exception",
            "migration." + migration.schema_id + "." + migration.from_version + "_to_" +
                migration.to_version,
            "Catch errors inside migration functions and return Result::Error."));
    }
    if (first.value() != second.value()) {
        return Result<nlohmann::json>::Error(migration_error(
            ErrorCode::kSchemaViolation,
            "schema migration is nondeterministic",
            "migration." + migration.schema_id + "." + migration.from_version + "_to_" +
                migration.to_version,
            "Migration functions must be pure and produce identical output for identical input."));
    }
    return Result<nlohmann::json>::Ok(std::move(first).value());
}

}  // namespace

Status MigrationRegistry::register_migration(SchemaMigration migration) {
    if (!migration_identity_valid(migration)) {
        return migration_error(ErrorCode::kInvalidArgument,
                               "schema migration declaration is invalid",
                               "migration",
                               "Set schema_id, distinct from/to versions, text-safe ids, and a callback.");
    }
    if (has_direct_migration(migration.schema_id, migration.from_version, migration.to_version)) {
        return migration_error(ErrorCode::kInvalidArgument,
                               "schema migration is already registered",
                               "migration." + migration.schema_id,
                               "Register each from_version -> to_version path once.");
    }
    migrations_.push_back(std::move(migration));
    return Status::Ok();
}

Result<nlohmann::json> MigrationRegistry::migrate(std::string_view schema_id,
                                                  std::string_view from_version,
                                                  std::string_view to_version,
                                                  const nlohmann::json& payload) const {
    if (schema_id.empty() || from_version.empty() || to_version.empty() ||
        contains_nul(schema_id) || contains_nul(from_version) || contains_nul(to_version)) {
        return Result<nlohmann::json>::Error(migration_error(
            ErrorCode::kInvalidArgument,
            "schema migration request is invalid",
            "schema_version",
            "Provide text-safe schema_id, from_version, and to_version."));
    }
    if (from_version == to_version) {
        return Result<nlohmann::json>::Ok(payload);
    }

    const auto path = find_path(migrations_, schema_id, from_version, to_version);
    if (path.empty()) {
        return Result<nlohmann::json>::Error(migration_error(
            ErrorCode::kPluginVersionMismatch,
            "schema migration path is not registered",
            "migration." + std::string(schema_id),
            "Register explicit migration steps or keep the locked schema version."));
    }

    nlohmann::json current = payload;
    for (const auto* step : path) {
        auto migrated = run_step_deterministically(*step, current);
        if (migrated.is_error()) return Result<nlohmann::json>::Error(migrated.status());
        current = std::move(migrated).value();
    }
    return Result<nlohmann::json>::Ok(std::move(current));
}

bool MigrationRegistry::has_direct_migration(std::string_view schema_id,
                                             std::string_view from_version,
                                             std::string_view to_version) const noexcept {
    return std::any_of(migrations_.begin(), migrations_.end(), [&](const SchemaMigration& migration) {
        return same_edge(migration, schema_id, from_version, to_version);
    });
}

}  // namespace schema
}  // namespace openocean
