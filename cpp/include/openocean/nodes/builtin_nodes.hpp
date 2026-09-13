#pragma once

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/base/status.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/schema/schema.hpp"
#include "openocean/types/pin_type.hpp"
#include "openocean/types/type_registry.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openocean::nodes {

using DataPayload = runtime::RunContext::DataPayload;

struct BuiltinRuntimeOptions {
    std::unordered_map<std::string, DataPayload> constant_payloads;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> parameter_maps;
    std::unordered_map<std::string, std::string> unit_targets;
    std::unordered_map<std::string, std::filesystem::path> load_paths;
    std::unordered_map<std::string, std::filesystem::path> save_paths;

    bool allow_parameter_overwrite = false;
    bool allow_output_overwrite = false;
    bool allow_path_traversal = false;
    std::size_t max_payload_bytes = 1024U * 1024U;
};

struct BuiltinNodeDescriptor {
    std::string manifest_node_id;
    std::string display_name;
    std::vector<std::string> input_pins;
    std::vector<std::string> output_pins;
};

struct BuiltinNodeResult {
    bool ok = true;
    diagnostics::Diagnostic diagnostic{};

    static BuiltinNodeResult success() noexcept;

    static BuiltinNodeResult failure(std::string code,
                                     std::string message,
                                     std::string node_id,
                                     std::string pin_id = {},
                                     std::string field_path = {},
                                     std::string suggestion = {});
};

class BuiltinNode {
public:
    virtual ~BuiltinNode() = default;

    [[nodiscard]] virtual const BuiltinNodeDescriptor& descriptor() const noexcept = 0;

    [[nodiscard]] virtual BuiltinNodeResult execute(const compiler::PlanNode& node,
                                                    runtime::RunContext& context,
                                                    const BuiltinRuntimeOptions& options) const = 0;
};

class NodeFactory {
public:
    virtual ~NodeFactory() = default;
    [[nodiscard]] virtual std::shared_ptr<const BuiltinNode> create() const = 0;
};

class BuiltinNodeRegistry {
public:
    [[nodiscard]] Status register_node(std::shared_ptr<const BuiltinNode> node);

    [[nodiscard]] const BuiltinNode* find_node(std::string_view manifest_node_id) const noexcept;
    [[nodiscard]] std::vector<BuiltinNodeDescriptor> descriptors() const;
    [[nodiscard]] Status install_into(runtime::NodeExecutorRegistry& registry,
                                      const BuiltinRuntimeOptions& options = {}) const;

private:
    std::unordered_map<std::string, std::shared_ptr<const BuiltinNode>> nodes_;
};

[[nodiscard]] BuiltinNodeRegistry make_default_builtin_node_registry();
[[nodiscard]] Status install_builtin_node_executors(runtime::NodeExecutorRegistry& registry,
                                                   const BuiltinRuntimeOptions& options = {});

[[nodiscard]] plugin::PluginManifest builtin_plugin_manifest();
[[nodiscard]] std::vector<schema::Schema> builtin_schemas();
[[nodiscard]] std::vector<types::PinType> builtin_pin_types();
[[nodiscard]] types::TypeRegistry builtin_type_registry();

}  // namespace openocean::nodes
