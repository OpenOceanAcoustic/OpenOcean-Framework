#pragma once
/// @file migration_registry.hpp
/// @brief M19 explicit schema migration registry.

#include "openocean/base/result.hpp"

#include <functional>
#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace schema {

using MigrationFunction = std::function<Result<nlohmann::json>(const nlohmann::json&)>;

struct SchemaMigration {
    std::string schema_id;
    std::string from_version;
    std::string to_version;
    MigrationFunction migrate;
};

class MigrationRegistry {
public:
    [[nodiscard]] Status register_migration(SchemaMigration migration);
    [[nodiscard]] Result<nlohmann::json> migrate(std::string_view schema_id,
                                                  std::string_view from_version,
                                                  std::string_view to_version,
                                                  const nlohmann::json& payload) const;
    [[nodiscard]] bool has_direct_migration(std::string_view schema_id,
                                            std::string_view from_version,
                                            std::string_view to_version) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return migrations_.size(); }
    void clear() noexcept { migrations_.clear(); }

private:
    std::vector<SchemaMigration> migrations_;
};

}  // namespace schema
}  // namespace openocean
