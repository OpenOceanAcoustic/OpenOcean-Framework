#pragma once

#include <compare>
#include <functional>
#include <initializer_list>
#include <nlohmann/json_fwd.hpp>
#include <string>

#include "openocean/contracts/endpoint.hpp"
#include "openocean/runtime/execution_context.hpp"

namespace openocean::runtime {
using Endpoint = contracts::Endpoint;
struct ExecutorKey {
    contracts::PluginId plugin_id;
    contracts::PluginVersion plugin_version;
    contracts::ManifestNodeId manifest_node_id;
    static ExecutorKey builtin(std::string node) {
        if (node.empty()) return {};
        return {{}, {}, contracts::ManifestNodeId(std::move(node))};
    }
    static ExecutorKey qualified(std::string plugin, std::string version, std::string node) {
        return {contracts::PluginId(std::move(plugin)),
                contracts::PluginVersion(std::move(version)),
                contracts::ManifestNodeId(std::move(node))};
    }
    [[nodiscard]] bool empty() const noexcept { return manifest_node_id.empty(); }
    [[nodiscard]] bool valid() const noexcept {
        return !manifest_node_id.empty() && plugin_id.empty() == plugin_version.empty();
    }
    [[nodiscard]] std::string diagnostic_text() const;
    auto operator<=>(const ExecutorKey&) const = default;
};
struct DataAddress {
    ContextAddress context = ContextAddress::root();
    Endpoint endpoint;
    contracts::SchemaId schema_id;
    contracts::TypeId type_id;
    [[nodiscard]] bool valid() const noexcept {
        return !endpoint.node_id.empty() && !endpoint.pin_id.empty() && !schema_id.empty() &&
               !type_id.empty();
    }
    auto operator<=>(const DataAddress&) const = default;
};
struct StateAddress {
    contracts::RunId run_id;
    ContextAddress instance = ContextAddress::root();
    contracts::StateId state_id;
    auto operator<=>(const StateAddress&) const = default;
};
struct LoopAddress {
    ContextAddress context = ContextAddress::root();
    contracts::NodeId node_id;
    auto operator<=>(const LoopAddress&) const = default;
};
[[nodiscard]] std::string context_component_identity(
    std::string_view domain, std::initializer_list<std::string_view> components);
void to_json(nlohmann::json&, const DataAddress&);
void from_json(const nlohmann::json&, DataAddress&);
void to_json(nlohmann::json&, const StateAddress&);
void from_json(const nlohmann::json&, StateAddress&);
}  // namespace openocean::runtime

namespace std {
template <>
struct hash<openocean::runtime::ExecutorKey> {
    size_t operator()(const openocean::runtime::ExecutorKey& key) const noexcept {
        size_t seed = hash<string>{}(key.plugin_id.value());
        auto add = [&](const string& component) {
            seed ^= hash<string>{}(component) + size_t{0x9e3779b9U} + (seed << 6U) + (seed >> 2U);
        };
        add(key.plugin_version.value());
        add(key.manifest_node_id.value());
        return seed;
    }
};
}  // namespace std
