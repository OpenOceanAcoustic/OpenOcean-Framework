#include "openocean/versioning/version_lock.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <string>
#include <tuple>

#include "openocean/versioning/version_contract.hpp"

namespace openocean {
namespace versioning {

namespace {

[[nodiscard]] std::vector<compiler::PlanPinContract> sorted_pins(
    std::vector<compiler::PlanPinContract> pins) {
    std::sort(pins.begin(), pins.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.pin_id, lhs.schema_id, lhs.contract_version, lhs.type_id) <
               std::tie(rhs.pin_id, rhs.schema_id, rhs.contract_version, rhs.type_id);
    });
    return pins;
}

void append_schema_facts(std::vector<SchemaVersionFact>& facts,
                         const std::vector<compiler::PlanPinContract>& pins,
                         std::string_view direction) {
    for (const auto& pin : sorted_pins(pins)) {
        if (pin.schema_id.empty()) continue;
        facts.push_back(SchemaVersionFact{
            .pin_id = std::string(direction) + "." + pin.pin_id,
            .schema_id = pin.schema_id,
            .schema_version = std::to_string(pin.contract_version),
        });
    }
}

}  // namespace

bool SchemaVersionFact::operator==(const SchemaVersionFact& rhs) const noexcept {
    return pin_id == rhs.pin_id && schema_id == rhs.schema_id &&
           schema_version == rhs.schema_version;
}

bool VersionLock::empty() const noexcept {
    return node_id.empty() && manifest_node_id.empty() && plugin_id.empty() &&
           plugin_version.empty() && abi_version.empty() && adapter_id.empty() &&
           adapter_version.empty() && dataset_mapping_id.empty() && contract_version == 0 &&
           schemas.empty();
}

std::map<std::string, std::string> VersionLock::to_snapshot_attributes(
    std::string_view prefix) const {
    const std::string p(prefix);
    std::map<std::string, std::string> attrs;
    attrs[p + ".node_id"] = node_id;
    attrs[p + ".manifest_node_id"] = manifest_node_id;
    attrs[p + ".plugin_id"] = plugin_id;
    attrs[p + ".plugin_version"] = plugin_version;
    attrs[p + ".abi_version"] = abi_version;
    attrs[p + ".adapter_id"] = adapter_id;
    attrs[p + ".adapter_version"] = adapter_version;
    attrs[p + ".dataset_mapping_id"] = dataset_mapping_id;
    attrs[p + ".contract_version"] = std::to_string(contract_version);
    attrs[p + ".schema.count"] = std::to_string(schemas.size());
    for (std::size_t i = 0; i < schemas.size(); ++i) {
        const auto item = p + ".schema." + std::to_string(i);
        attrs[item + ".pin_id"] = schemas[i].pin_id;
        attrs[item + ".schema_id"] = schemas[i].schema_id;
        attrs[item + ".schema_version"] = schemas[i].schema_version;
    }
    return attrs;
}

bool VersionLock::operator==(const VersionLock& rhs) const noexcept {
    return node_id == rhs.node_id && manifest_node_id == rhs.manifest_node_id &&
           plugin_id == rhs.plugin_id && plugin_version == rhs.plugin_version &&
           abi_version == rhs.abi_version && adapter_id == rhs.adapter_id &&
           adapter_version == rhs.adapter_version && dataset_mapping_id == rhs.dataset_mapping_id &&
           contract_version == rhs.contract_version && schemas == rhs.schemas;
}

const VersionLock* VersionLockSet::find_node(std::string_view node_id) const noexcept {
    const auto it = std::find_if(nodes.begin(), nodes.end(),
                                 [&](const VersionLock& lock) { return lock.node_id == node_id; });
    return it == nodes.end() ? nullptr : &(*it);
}

std::map<std::string, std::string> VersionLockSet::to_snapshot_attributes(
    std::string_view prefix) const {
    std::map<std::string, std::string> attrs;
    const std::string p(prefix);
    attrs[p + ".node.count"] = std::to_string(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto node_attrs = nodes[i].to_snapshot_attributes(p + ".node." + std::to_string(i));
        attrs.insert(node_attrs.begin(), node_attrs.end());
    }
    return attrs;
}

VersionLock make_version_lock(const compiler::PlanNode& node) {
    VersionLock lock;
    lock.node_id = node.node_id;
    lock.manifest_node_id = node.manifest_node_id;
    lock.plugin_id = node.plugin_id;
    lock.plugin_version = node.plugin_version;
    lock.abi_version = node.abi_version;
    lock.adapter_id = node.adapter_id;
    lock.adapter_version = node.adapter_version;
    lock.dataset_mapping_id = node.dataset_mapping_id;
    lock.contract_version = node.contract_version;
    append_schema_facts(lock.schemas, node.inputs, "input");
    append_schema_facts(lock.schemas, node.outputs, "output");
    return lock;
}

VersionLockSet make_version_locks(const compiler::ExecutionPlan& plan) {
    VersionLockSet set;
    set.nodes.reserve(plan.nodes.size());
    for (const auto& node : plan.nodes) {
        set.nodes.push_back(make_version_lock(node));
    }
    return set;
}

void feed_version_lock(cache::FingerprintBuilder& builder, std::string_view prefix,
                       const VersionLock& lock) {
    const std::string p(prefix);
    builder.feed_param(p + ".node_id", lock.node_id);
    builder.feed_param(p + ".manifest_node_id", lock.manifest_node_id);
    if (!lock.plugin_id.empty() && !lock.plugin_version.empty()) {
        builder.feed_plugin_version(lock.plugin_id, lock.plugin_version);
    }
    builder.feed_param(p + ".abi_version", lock.abi_version);
    builder.feed_param(p + ".adapter_id", lock.adapter_id);
    builder.feed_param(p + ".adapter_version", lock.adapter_version);
    builder.feed_param(p + ".dataset_mapping_id", lock.dataset_mapping_id);
    builder.feed_schema_version(p + ".contract." + lock.manifest_node_id,
                                static_cast<int>(lock.contract_version));
    builder.feed_param(p + ".schema.count", static_cast<std::int64_t>(lock.schemas.size()));
    for (std::size_t i = 0; i < lock.schemas.size(); ++i) {
        const auto item = p + ".schema." + std::to_string(i);
        builder.feed_param(item + ".pin_id", lock.schemas[i].pin_id);
        builder.feed_param(item + ".schema_id", lock.schemas[i].schema_id);
        const auto& version = lock.schemas[i].schema_version;
        int contract_version = 0;
        const auto integer =
            std::from_chars(version.data(), version.data() + version.size(), contract_version);
        if (integer.ec == std::errc{} && integer.ptr == version.data() + version.size() &&
            contract_version > 0) {
            builder.feed_schema_version(lock.schemas[i].schema_id, contract_version);
        } else {
            auto parsed = versioning::parse_semantic_version(version);
            if (parsed.ok() && parsed.value().major > 0 &&
                parsed.value().major <=
                    static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
                builder.feed_schema_version(lock.schemas[i].schema_id,
                                            static_cast<int>(parsed.value().major));
            }
        }
        builder.feed_param(item + ".schema_version", version);
    }
}

}  // namespace versioning
}  // namespace openocean
