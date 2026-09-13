#include "python_declarations.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/python/python_worker.hpp"
#include "python_support.hpp"
namespace openocean::python {
namespace detail {
[[nodiscard]] schema::Field python_field(std::string name, schema::FieldType type, bool required,
                                         std::string description) {
    schema::Field field;
    field.name = std::move(name);
    field.type = type;
    field.required = required;
    field.description = std::move(description);
    return field;
}

[[nodiscard]] plugin::NodeManifest python_node_manifest() {
    plugin::NodeManifest manifest;
    manifest.id = owned(kPythonExternalNodeId);
    manifest.display_name = "External Python Worker";
    manifest.parameter_schemas = {owned(kPythonWorkerSpecSchemaId)};
    manifest.input_schemas = {owned(kPythonJsonSchemaId)};
    manifest.output_schemas = {owned(kPythonJsonSchemaId)};
    manifest.input_modes = {plugin::InputMode::kMemory, plugin::InputMode::kOfflineFile};
    manifest.streaming_modes = {plugin::StreamingMode::kNone};
    return manifest;
}

[[nodiscard]] types::PinType python_pin_type() {
    types::PinType type;
    type.id = owned(kPythonJsonTypeId);
    type.schema_id = owned(kPythonJsonSchemaId);
    type.contract_version = 1;
    return type;
}

}  // namespace detail
using namespace detail;
plugin::PluginManifest python_plugin_manifest() {
    plugin::PluginManifest manifest;
    manifest.plugin_id = owned(kPythonPluginId);
    manifest.name = "OpenOcean Python Worker";
    manifest.version = "0.9.0";
    manifest.abi_version = "m09";
    manifest.runtime_requirements = {plugin::RuntimeRequirement{"openocean.runtime", ">=0.8"}};
    manifest.nodes = {python_node_manifest()};
    return manifest;
}

std::vector<schema::Schema> python_schemas() {
    schema::Schema json_payload;
    json_payload.name = owned(kPythonJsonSchemaId);
    json_payload.version = 1;
    json_payload.description =
        "Generic JSON payload exchanged between Blueprint nodes and isolated Python workers.";
    json_payload.fields = {
        python_field("payload", schema::FieldType::kObject, false,
                     "Optional envelope for arbitrary Python input or output JSON."),
    };

    schema::Schema spec;
    spec.name = owned(kPythonWorkerSpecSchemaId);
    spec.version = 1;
    spec.description =
        "Process-isolated Python worker launch, protocol, timeout, artifact, and cache contract.";
    spec.fields = {
        python_field("python_executable", schema::FieldType::kString, true,
                     "Trusted Python interpreter path."),
        python_field("worker_script", schema::FieldType::kString, true,
                     "Trusted worker entry script."),
        python_field("arguments", schema::FieldType::kArray, false, "Additional worker arguments."),
        python_field("staging_root", schema::FieldType::kString, false,
                     "Writable staging root directory."),
        python_field("allowed_artifact_roots", schema::FieldType::kArray, false,
                     "Allowed artifact roots."),
        python_field("environment", schema::FieldType::kObject, false,
                     "Worker environment overrides."),
        python_field("environment_spec", schema::FieldType::kObject, false,
                     "Resolved Python environment contract."),
        python_field("pipe_contract", schema::FieldType::kObject, false,
                     "Explicit stdio pipe transport contract."),
        python_field("protocol_version", schema::FieldType::kString, true, "Protocol version."),
        python_field("output_pin_id", schema::FieldType::kString, false,
                     "Output pin receiving worker result."),
        python_field("cache_identity", schema::FieldType::kString, true,
                     "Stable worker contract identity."),
        python_field("timeout_millis", schema::FieldType::kInt64, false,
                     "Process timeout in milliseconds."),
        python_field("max_stdout_bytes", schema::FieldType::kInt64, false,
                     "Captured stdout byte limit."),
        python_field("max_stderr_bytes", schema::FieldType::kInt64, false,
                     "Captured stderr byte limit."),
        python_field("max_message_bytes", schema::FieldType::kInt64, false,
                     "Single protocol message byte limit."),
        python_field("allow_path_traversal", schema::FieldType::kBool, false,
                     "Allow trusted tests to escape staging."),
    };

    return {json_payload, spec};
}

std::vector<types::PinType> python_pin_types() { return {python_pin_type()}; }

types::TypeRegistry python_type_registry() {
    types::TypeRegistry registry;
    for (auto type : python_pin_types()) {
        const auto result = registry.register_type(std::move(type));
        if (!result.ok()) throw std::logic_error("python PinType registration failed");
    }
    return registry;
}

}  // namespace openocean::python
