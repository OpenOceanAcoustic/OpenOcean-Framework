#pragma once
/// @file version_lock.hpp
/// @brief M19 reproducibility facts for cache keys and RunSnapshot attributes.

#include "openocean/cache/fingerprint.hpp"
#include "openocean/compiler/execution_plan.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace versioning {

struct SchemaVersionFact {
    std::string pin_id;
    std::string schema_id;
    std::string schema_version;

    [[nodiscard]] bool operator==(const SchemaVersionFact& rhs) const noexcept;
};

struct VersionLock {
    std::string node_id;
    std::string manifest_node_id;
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string adapter_id;
    std::string adapter_version;
    std::string dataset_mapping_id;
    std::uint32_t contract_version = 0;
    std::vector<SchemaVersionFact> schemas;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::map<std::string, std::string> to_snapshot_attributes(
        std::string_view prefix) const;
    [[nodiscard]] bool operator==(const VersionLock& rhs) const noexcept;
};

struct VersionLockSet {
    std::vector<VersionLock> nodes;

    [[nodiscard]] const VersionLock* find_node(std::string_view node_id) const noexcept;
    [[nodiscard]] std::map<std::string, std::string> to_snapshot_attributes(
        std::string_view prefix) const;
};

[[nodiscard]] VersionLock make_version_lock(const compiler::PlanNode& node);
[[nodiscard]] VersionLockSet make_version_locks(const compiler::ExecutionPlan& plan);
void feed_version_lock(cache::FingerprintBuilder& builder,
                       std::string_view prefix,
                       const VersionLock& lock);

}  // namespace versioning
}  // namespace openocean
