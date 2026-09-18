#include "sdk_codegen.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iterator>
#include <nlohmann/json.hpp>
#include <sstream>
#include <system_error>
#include <utility>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/io/yaml.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/wire/stable_abi.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"
#include "sdk_validation.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] std::vector<EditorFieldSpec> stable_fields(const EditorPayloadSpec& payload) {
    auto fields = payload.fields;
    std::stable_sort(fields.begin(), fields.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.display_order < rhs.display_order;
    });
    return fields;
}
[[nodiscard]] std::string safe_token(std::string_view value) {
    std::string token;
    token.reserve(value.size());
    for (const char ch : value) {
        const bool ok =
            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        token.push_back(ok ? ch : '_');
    }
    if (token.empty()) token = "openocean_plugin";
    return token;
}
[[nodiscard]] std::string bounded_stub_token(const PluginStubDescriptor& descriptor) {
    constexpr std::size_t kReadablePrefixBytes = 20U;
    constexpr std::size_t kDigestCharacters = 20U;

    const auto identity = !descriptor.manifest_node_id.empty()
                              ? std::string_view(descriptor.manifest_node_id)
                          : !descriptor.schema_id.empty() ? std::string_view(descriptor.schema_id)
                                                          : std::string_view(descriptor.name);
    auto prefix = safe_token(identity);
    if (prefix.size() > kReadablePrefixBytes) {
        prefix.resize(kReadablePrefixBytes);
    }

    hashing::HashBuilder builder;
    builder.update("openocean.sdk.stub_path.v1");
    builder.update(descriptor.plugin_id);
    builder.update("\0");
    builder.update(descriptor.plugin_version);
    builder.update("\0");
    builder.update(descriptor.name);
    builder.update("\0");
    builder.update(std::to_string(static_cast<int>(descriptor.target)));
    const auto digest = builder.finalize().to_hex().substr(0U, kDigestCharacters);
    return prefix + "_" + digest;
}
[[nodiscard]] std::filesystem::path interface_file_path(const contracts::PayloadSchema& schema) {
    return std::filesystem::path("interfaces") / (safe_token(schema.schema_id) + ".json");
}
[[nodiscard]] OrderedJson interface_metadata_json(const contracts::PayloadSchema& schema) {
    OrderedJson metadata;
    metadata["format"] = "openocean.stable_interface.v1";
    metadata["stable_abi_version"] = std::string(wire::kStableAbiVersion);
    metadata["payload_encoding"] = std::string(wire::kStablePayloadEncoding);
    metadata["schema_id"] = schema.schema_id;
    metadata["schema_version"] = schema.schema_version;
    metadata["interface_hash"] = wire::interface_hash_for_schema(schema);
    auto canonical = OrderedJson(wire::canonical_payload_schema_object(schema));
    metadata["canonical_schema"] =
        canonical.is_discarded() ? OrderedJson::object() : std::move(canonical);
    return metadata;
}
[[nodiscard]] OrderedJson interface_package_entry(const contracts::PayloadSchema& schema) {
    return OrderedJson{
        {"schema_id", schema.schema_id},
        {"schema_version", schema.schema_version},
        {"interface_hash", wire::interface_hash_for_schema(schema)},
        {"path", rel_string(interface_file_path(schema))},
    };
}
[[nodiscard]] OrderedJson sdk_log_options_json(const SdkLogOptions& options) {
    OrderedJson log;
    log["enabled"] = options.enabled;
    log["minimum_level"] = owned(to_string(options.minimum_level));
    log["capture_stdout"] = options.capture_stdout;
    log["capture_stderr"] = options.capture_stderr;
    log["include_payload_summary"] = options.include_payload_summary;
    log["include_artifact_summary"] = options.include_artifact_summary;
    log["max_bytes_per_run"] = options.max_bytes_per_run;
    log["relative_log_path"] = rel_string(options.relative_log_path);
    log["attributes"] = OrderedJson::object();
    for (const auto& [key, value] : options.attributes) {
        log["attributes"][key] = value;
    }
    return log;
}
[[nodiscard]] std::string sdk_log_readme(const PluginSdkPackage& package) {
    std::ostringstream out;
    out << "# OpenOcean SDK developer log\n\n";
    out << "This package declares an opt-in developer log policy for plugin "
           "authors.\n";
    out << "The runtime truth remains RunSnapshot, diagnostics, output "
           "descriptors, and reports generated from snapshots.\n\n";
    out << "- plugin_id: " << package.spec.plugin_id << "\n";
    out << "- plugin_version: " << package.spec.version << "\n";
    out << "- minimum_level: " << to_string(package.sdk_log.minimum_level) << "\n";
    out << "- relative_log_path: " << rel_string(package.sdk_log.relative_log_path) << "\n";
    out << "- max_bytes_per_run: " << package.sdk_log.max_bytes_per_run << "\n";
    out << "- capture_stdout: " << (package.sdk_log.capture_stdout ? "true" : "false") << "\n";
    out << "- capture_stderr: " << (package.sdk_log.capture_stderr ? "true" : "false") << "\n\n";
    out << "Use this log only for development inspection. Do not store the only "
           "copy of payloads, artifacts, or reproducibility facts in logs.\n";
    out << "Large outputs should be returned as framework-owned artifacts and "
           "summarized in RunSnapshot.\n";
    return out.str();
}
[[nodiscard]] std::string sdk_log_example(const PluginSdkPackage& package) {
    std::ostringstream out;
    out << "2026-01-01T00:00:00Z INFO plugin=" << package.spec.plugin_id
        << " version=" << package.spec.version
        << " node=sample_node message=\"worker initialized\"\n";
    out << "2026-01-01T00:00:00Z DEBUG plugin=" << package.spec.plugin_id
        << " node=sample_node message=\"payload summary: fields validated\"\n";
    out << "2026-01-01T00:00:00Z INFO plugin=" << package.spec.plugin_id
        << " node=sample_node message=\"output summary: artifact descriptors committed\"\n";
    return out.str();
}
[[nodiscard]] std::string python_type_for(contracts::PayloadValueType type) {
    switch (type) {
        case contracts::PayloadValueType::kString:
            return "str";
        case contracts::PayloadValueType::kFloat64:
            return "float";
        case contracts::PayloadValueType::kInt64:
            return "int";
        case contracts::PayloadValueType::kBool:
            return "bool";
        case contracts::PayloadValueType::kJson:
            return "dict[str, object]";
        case contracts::PayloadValueType::kArrayFloat64:
        case contracts::PayloadValueType::kTensorFloat64:
            return "list[float]";
        case contracts::PayloadValueType::kArtifactRef:
            return "str";
        case contracts::PayloadValueType::kUnknown:
            return "object";
    }
    return "object";
}
[[nodiscard]] OrderedJson field_json(const EditorFieldSpec& field) {
    OrderedJson j;
    j["id"] = field.id;
    j["display_name"] = field.display_name.empty() ? field.id : field.display_name;
    j["display_order"] = field.display_order;
    j["type"] = owned(contracts::to_string(field.type));
    j["required"] = field.required;
    auto default_result = editor_field_default_object(field);
    if (!default_result.ok()) throw std::invalid_argument(default_result.status().message());
    if (default_result.value()) j["default_value_object"] = *default_result.value();
    j["unit"] = field.unit;
    if (field.min) j["min"] = *field.min;
    if (field.max) j["max"] = *field.max;
    j["enum_values"] = field.enum_values;
    j["shape"] = field.shape;
    j["semantic_tags"] = field.semantic_tags;
    j["description"] = field.description;
    j["editor"] = OrderedJson{
        {"display_order", field.display_order},
        {"display_name", field.display_name.empty() ? field.id : field.display_name},
        {"group", field.group},
        {"parent_path", field.parent_path},
        {"visibility", field.visibility.empty() ? "normal" : field.visibility},
        {"importance", std::string(to_string(field.importance))},
        {"widget", field.widget},
        {"connectable", field.connectable},
    };
    return j;
}
[[nodiscard]] bool is_python_keyword(std::string_view value) noexcept {
    static constexpr std::string_view keywords[] = {
        "False", "None",     "True",  "and",    "as",   "assert", "async",  "await",    "break",
        "class", "continue", "def",   "del",    "elif", "else",   "except", "finally",  "for",
        "from",  "global",   "if",    "import", "in",   "is",     "lambda", "nonlocal", "not",
        "or",    "pass",     "raise", "return", "try",  "while",  "with",   "yield",
    };
    return std::find(std::begin(keywords), std::end(keywords), value) != std::end(keywords);
}
[[nodiscard]] std::string python_identifier_for(std::string_view field_id) {
    std::string out;
    out.reserve(field_id.size());
    for (char ch : field_id) {
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) || ch == '_') {
            out.push_back(ch);
        } else {
            out.push_back('_');
        }
    }
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front()))) {
        out.insert(out.begin(), '_');
    }
    if (is_python_keyword(out)) out += "_";
    return out;
}
[[nodiscard]] std::string python_literal_from_json(const OrderedJson& value) {
    if (value.is_null()) return "None";
    if (value.is_boolean()) return value.get<bool>() ? "True" : "False";
    if (value.is_string()) return OrderedJson(value.get<std::string>()).dump();
    if (value.is_number()) return value.dump();
    if (value.is_array()) {
        std::string out = "[";
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (i != 0U) out += ", ";
            out += python_literal_from_json(value.at(i));
        }
        out += "]";
        return out;
    }
    if (value.is_object()) {
        std::string out = "{";
        bool first = true;
        for (const auto& [key, item] : value.items()) {
            if (!first) out += ", ";
            first = false;
            out += OrderedJson(key).dump();
            out += ": ";
            out += python_literal_from_json(item);
        }
        out += "}";
        return out;
    }
    return "None";
}
[[nodiscard]] bool python_default_literal(const EditorFieldSpec& field, std::string& out) {
    auto parsed = editor_field_default_object(field);
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    if (!parsed.value()) return false;
    out = python_literal_from_json(OrderedJson(*parsed.value()));
    return true;
}
[[nodiscard]] std::string pydantic_class_source(const EditorPayloadSpec& payload,
                                                const std::string& class_name) {
    std::string source;
    source += "from pydantic import BaseModel, ConfigDict, Field\n\n";
    source += "class " + class_name + "(BaseModel):\n";
    source += "    model_config = ConfigDict(populate_by_name=True)\n";
    const auto fields = stable_fields(payload);
    if (fields.empty()) {
        source += "    pass\n";
        return source;
    }
    for (const auto& field : fields) {
        const auto type = python_type_for(field.type);
        const auto identifier = python_identifier_for(field.id);
        source += "    ";
        source += identifier;
        source += ": ";
        source += type;
        if (!field.required) source += " | None";
        source += " = Field(";
        if (field.required) {
            source += "...";
        } else if (std::string default_literal; python_default_literal(field, default_literal)) {
            source += "default=" + default_literal;
        } else {
            source += "default=None";
        }
        source += ", alias=\"" + field.id + "\", description=\"" + field.description + "\")\n";
    }
    return source;
}
[[nodiscard]] OrderedJson node_json(const EditorNodeSpec& node) {
    OrderedJson j;
    j["id"] = node.id;
    j["display_name"] = node.display_name;
    j["parameter_schema_ids"] = node.parameter_schema_ids;
    j["input_schema_ids"] = node.input_schema_ids;
    j["output_schema_ids"] = node.output_schema_ids;
    return j;
}
}  // namespace sdk_detail

PluginStubDescriptor build_cpp_sdk_stub_descriptor(const EditorPluginSpec& spec) {
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kCppSdk));
    body["include"] = "openocean/plugin/sdk.hpp";
    body["builder"] = "openocean::plugin::PluginSdkBuilder";
    body["plugin_id"] = spec.plugin_id;
    body["plugin_version"] = spec.version;
    body["payload_count"] = spec.payloads.size();
    body["node_count"] = spec.nodes.size();
    body["payloads"] = OrderedJson::array();
    for (const auto& payload : spec.payloads) {
        OrderedJson item;
        item["schema_id"] = payload.schema_id;
        item["schema_version"] = payload.schema_version;
        body["payloads"].push_back(std::move(item));
    }
    body["nodes"] = OrderedJson::array();
    for (const auto& node : spec.nodes) {
        body["nodes"].push_back(node_json(node));
    }

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kCppSdk;
    descriptor.name = spec.plugin_id + ".cpp_sdk";
    descriptor.plugin_id = spec.plugin_id;
    descriptor.plugin_version = spec.version;
    if (!spec.nodes.empty()) descriptor.manifest_node_id = spec.nodes.front().id;
    descriptor.entrypoint = "openocean::plugin::PluginSdkBuilder";
    descriptor.transport = "in_process";
    descriptor.protocol = "openocean.plugin.sdk.v1";
    descriptor.body = std::move(body);
    return descriptor;
}

PluginStubDescriptor build_python_pydantic_stub_descriptor(const EditorPluginSpec& plugin,
                                                           const EditorPayloadSpec& payload,
                                                           std::string class_name) {
    const auto fields = stable_fields(payload);
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kPythonPydantic));
    body["class_name"] = class_name;
    body["plugin_id"] = plugin.plugin_id;
    body["plugin_version"] = plugin.version;
    body["schema_id"] = payload.schema_id;
    body["schema_version"] = payload.schema_version;
    body["fields"] = OrderedJson::array();
    body["class_source"] = pydantic_class_source(payload, class_name);

    std::vector<std::string> order;
    order.reserve(fields.size());
    for (const auto& field : fields) {
        order.push_back(field.id);
        body["fields"].push_back(field_json(field));
    }

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kPythonPydantic;
    descriptor.name = plugin.plugin_id + "." + payload.schema_id + ".pydantic";
    descriptor.plugin_id = plugin.plugin_id;
    descriptor.plugin_version = plugin.version;
    if (!plugin.nodes.empty()) descriptor.manifest_node_id = plugin.nodes.front().id;
    descriptor.schema_id = payload.schema_id;
    descriptor.schema_version = payload.schema_version;
    descriptor.entrypoint = std::move(class_name);
    descriptor.transport = "in_process";
    descriptor.protocol = "pydantic.v2";
    descriptor.body = std::move(body);
    descriptor.field_order = std::move(order);
    return descriptor;
}

PluginStubDescriptor build_command_executable_stub_descriptor(const EditorPluginSpec& plugin,
                                                              const EditorNodeSpec& node,
                                                              std::string executable_token) {
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kCommandExecutable));
    body["plugin_id"] = plugin.plugin_id;
    body["plugin_version"] = plugin.version;
    body["manifest_node_id"] = node.id;
    body["protocol"] = "openocean.command_runtime.v1";
    body["executable"] = executable_token;
    body["arguments"] = OrderedJson::array({"--input", "{input}", "--output", "{output}"});
    body["staging"] = OrderedJson{{"input_file", "input.json"},
                                  {"output_file", "output.json"},
                                  {"require_json_input", true},
                                  {"require_json_output", true}};
    body["node"] = node_json(node);
    body["cache_identity_hint"] = plugin.plugin_id + ":" + node.id + ":" + plugin.version;

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kCommandExecutable;
    descriptor.name = plugin.plugin_id + "." + node.id + ".command";
    descriptor.plugin_id = plugin.plugin_id;
    descriptor.plugin_version = plugin.version;
    descriptor.manifest_node_id = node.id;
    if (!node.input_schema_ids.empty()) descriptor.schema_id = node.input_schema_ids.front();
    descriptor.entrypoint = std::move(executable_token);
    descriptor.transport = "process";
    descriptor.protocol = "openocean.command_runtime.v1";
    descriptor.body = std::move(body);
    return descriptor;
}

PluginStubDescriptor build_process_worker_stub_descriptor(const EditorPluginSpec& plugin,
                                                          const EditorNodeSpec& node,
                                                          std::string executable_token,
                                                          bool shared_artifacts) {
    constexpr auto protocol = "openocean.process_worker.v3";
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kProcessWorker));
    body["plugin_id"] = plugin.plugin_id;
    body["plugin_version"] = plugin.version;
    body["manifest_node_id"] = node.id;
    body["protocol"] = protocol;
    body["executable"] = executable_token;
    body["arguments"] = OrderedJson::array();
    body["node"] = node_json(node);
    body["pool"] =
        OrderedJson{{"required", true}, {"worker_concurrency", "process_per_request_lane"}};
    body["capabilities"] = OrderedJson{
        {"shared_artifacts", shared_artifacts},
        {"shared_artifact_layouts",
         shared_artifacts ? OrderedJson::array({"openocean.shared.v2"}) : OrderedJson::array()},
        {"artifact_transports", shared_artifacts ? OrderedJson::array({"shared_memory", "file"})
                                                 : OrderedJson::array({"file"})},
    };
    body["cache_identity_hint"] =
        plugin.plugin_id + ":" + node.id + ":" + plugin.version + ":" + protocol;

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kProcessWorker;
    descriptor.name = plugin.plugin_id + "." + node.id + ".process_worker";
    descriptor.plugin_id = plugin.plugin_id;
    descriptor.plugin_version = plugin.version;
    descriptor.manifest_node_id = node.id;
    if (!node.input_schema_ids.empty()) descriptor.schema_id = node.input_schema_ids.front();
    descriptor.entrypoint = std::move(executable_token);
    descriptor.transport = "process_pool";
    descriptor.protocol = protocol;
    descriptor.body = std::move(body);
    descriptor.requires_shared_artifacts = shared_artifacts;
    return descriptor;
}

namespace sdk_detail {
[[nodiscard]] OrderedJson sample_pin(std::string id, std::string display_name,
                                     std::string direction, std::string schema_id) {
    OrderedJson pin;
    pin["id"] = std::move(id);
    pin["display_name"] = std::move(display_name);
    pin["direction"] = std::move(direction);
    pin["kind"] = "data";
    pin["contract_version"] = 1;
    pin["type_id"] = schema_id + ".payload";
    pin["schema_id"] = std::move(schema_id);
    return pin;
}
[[nodiscard]] OrderedJson sample_graph_for(const EditorPluginSpec& plugin,
                                           const EditorNodeSpec& node) {
    OrderedJson graph;
    graph["id"] = plugin.plugin_id + ".sdk.sample";
    graph["metadata"] = OrderedJson{
        {"name", plugin.name + " SDK sample"},
        {"version", 1},
        {"description", "Minimal SDK-generated sample graph for runtime feasibility checks."},
        {"ui", OrderedJson::object()},
    };

    OrderedJson graph_node;
    graph_node["id"] = "sample_node";
    graph_node["manifest_node_id"] = node.id;
    graph_node["display_name"] = node.display_name.empty() ? node.id : node.display_name;
    graph_node["plugin_id"] = plugin.plugin_id;
    graph_node["plugin_version"] = plugin.version;
    graph_node["abi_version"] = plugin.abi_version;
    graph_node["contract_version"] = 1;
    graph_node["input_mode"] =
        node.input_modes.empty() ? "memory" : owned(to_string(node.input_modes.front()));
    graph_node["streaming_mode"] =
        node.streaming_modes.empty() ? "none" : owned(to_string(node.streaming_modes.front()));
    graph_node["metadata"] = OrderedJson{
        {"position_x", 0.0},
        {"position_y", 0.0},
        {"comment",
         "SDK-generated smoke node. Runtime host patches installed-worker cache identity."},
        {"ui", OrderedJson::object()},
    };
    graph_node["inputs"] = OrderedJson::array();
    if (!node.input_schema_ids.empty()) {
        graph_node["inputs"].push_back(
            sample_pin("input", "Input", "input", node.input_schema_ids.front()));
    }
    graph_node["outputs"] = OrderedJson::array();
    if (!node.output_schema_ids.empty()) {
        graph_node["outputs"].push_back(
            sample_pin("output", "Output", "output", node.output_schema_ids.front()));
    }

    graph["nodes"] = OrderedJson::array({std::move(graph_node)});
    graph["edges"] = OrderedJson::array();
    graph["subgraphs"] = OrderedJson::array();
    return graph;
}
void set_sample_field(OrderedJson& root, std::string_view field_path, OrderedJson value) {
    auto path = core::FieldPath::parse_legacy_dot(field_path);
    if (!path.ok()) throw std::invalid_argument(path.status().message());
    nlohmann::json object = root;
    auto status = path.value().assign(object, nlohmann::json(value), true);
    if (!status.ok()) throw std::invalid_argument(status.message());
    root = std::move(object);
}
[[nodiscard]] OrderedJson sample_payload_for(const EditorPayloadSpec& payload) {
    OrderedJson sample = OrderedJson::object();
    for (const auto& field : stable_fields(payload)) {
        OrderedJson value;
        auto default_result = editor_field_default_object(field);
        if (!default_result.ok()) throw std::invalid_argument(default_result.status().message());
        if (default_result.value()) {
            value = *default_result.value();
        } else {
            switch (field.type) {
                case contracts::PayloadValueType::kString:
                case contracts::PayloadValueType::kArtifactRef:
                    value = "";
                    break;
                case contracts::PayloadValueType::kFloat64:
                case contracts::PayloadValueType::kInt64:
                    value = 0;
                    break;
                case contracts::PayloadValueType::kBool:
                    value = false;
                    break;
                case contracts::PayloadValueType::kJson:
                    value = OrderedJson::object();
                    break;
                case contracts::PayloadValueType::kArrayFloat64:
                case contracts::PayloadValueType::kTensorFloat64:
                    value = OrderedJson::array();
                    break;
                case contracts::PayloadValueType::kUnknown:
                    value = nullptr;
                    break;
            }
        }
        set_sample_field(sample, field.id, std::move(value));
    }
    return sample;
}
}  // namespace sdk_detail

PluginSdkPackage build_sdk_package_from_spec(const EditorPluginSpec& spec,
                                             SdkExecutorKind executor_kind,
                                             const std::string& command_entrypoint,
                                             bool shared_artifacts, SdkLogOptions sdk_log) {
    PluginSdkPackage package;
    package.spec = spec;
    package.sdk_log = std::move(sdk_log);
    package.export_result = export_editor_plugin(package.spec);
    package.stubs.validation = package.export_result.validation;
    package.stubs.validation.merge(validate_sdk_log_options(package.sdk_log));

    if (executor_kind == SdkExecutorKind::kUnknown) {
        add_error(package.stubs.validation, "OO-SDK-BIND-001",
                  "interface_bind executor kind is unknown", "executor_kind",
                  "Use in_process_cpp, python_pydantic, or command_executable.");
    }
    if ((executor_kind == SdkExecutorKind::kCommandExecutable ||
         executor_kind == SdkExecutorKind::kProcessWorker) &&
        command_entrypoint.empty()) {
        add_error(package.stubs.validation, "OO-SDK-BIND-002",
                  "process executor entrypoint is required", "command_entrypoint",
                  "Declare the executable token used by generated process stubs.");
    }
    if (shared_artifacts && executor_kind != SdkExecutorKind::kProcessWorker) {
        add_error(package.stubs.validation, "OO-SDK-BIND-003",
                  "shared artifact capability requires process_worker executor kind",
                  "shared_artifacts",
                  "Set executor_kind(process_worker) before enabling shared artifacts.");
    }

    if (!package.export_result.ok()) {
        return package;
    }

    package.stubs.descriptors.push_back(build_cpp_sdk_stub_descriptor(package.spec));
    for (const auto& payload : package.spec.payloads) {
        auto class_name = safe_token(payload.schema_id);
        if (class_name.empty() || !((class_name.front() >= 'a' && class_name.front() <= 'z') ||
                                    (class_name.front() >= 'A' && class_name.front() <= 'Z') ||
                                    class_name.front() == '_')) {
            class_name.insert(0, "Payload_");
        }
        class_name += "_Model";
        package.stubs.descriptors.push_back(
            build_python_pydantic_stub_descriptor(package.spec, payload, std::move(class_name)));
    }
    for (const auto& node : package.spec.nodes) {
        if (executor_kind == SdkExecutorKind::kBlueprintProgram ||
            executor_kind == SdkExecutorKind::kPythonPydantic) {
            continue;
        }
        if (executor_kind == SdkExecutorKind::kProcessWorker) {
            package.stubs.descriptors.push_back(build_process_worker_stub_descriptor(
                package.spec, node, command_entrypoint, shared_artifacts));
        } else {
            package.stubs.descriptors.push_back(
                build_command_executable_stub_descriptor(package.spec, node, command_entrypoint));
        }
    }
    package.stubs.validation.merge(validate_stub_package(package.stubs));
    return package;
}

std::vector<GeneratedFile> generate_sdk_files(const PluginSdkPackage& package,
                                              const ApkgBuildOptions& options) {
    std::vector<GeneratedFile> files;
    if (!package.ok()) return files;

    files.push_back(GeneratedFile{GeneratedFileKind::kManifestJson, "manifest.json",
                                  package.manifest().to_json()});

    for (const auto& payload : package.export_result.payloads) {
        const auto schema_name = safe_token(payload.schema.schema_id);
        files.push_back(GeneratedFile{GeneratedFileKind::kSchemaJson,
                                      std::filesystem::path("schemas") / (schema_name + ".json"),
                                      payload.schema.to_json()});
        files.push_back(GeneratedFile{GeneratedFileKind::kInterfaceJson,
                                      interface_file_path(payload.schema),
                                      interface_metadata_json(payload.schema).dump()});
        files.push_back(GeneratedFile{
            GeneratedFileKind::kEditorJson,
            std::filesystem::path("editor") / "payloads" / (schema_name + ".json"),
            payload.editor_object ? payload.editor_object->dump() : payload.editor_json});
        const auto editor_json = payload.editor_object
                                     ? *payload.editor_object
                                     : OrderedJson(io::parse_json_or_throw(payload.editor_json));
        if (!editor_json.is_discarded()) {
            auto editor_yaml = io::json_to_yaml(editor_json);
            if (editor_yaml.ok()) {
                files.push_back(GeneratedFile{
                    GeneratedFileKind::kEditorYaml,
                    std::filesystem::path("editor") / "payloads" / (schema_name + ".yaml"),
                    std::move(editor_yaml).value()});
            }
        }
    }

    auto package_spec_result = sdk_package_spec_object(package);
    if (!package_spec_result.ok())
        throw std::invalid_argument(package_spec_result.status().message());
    const auto package_spec = std::move(package_spec_result).value();
    // The declared package entrypoint is independent of the source file name.
    auto runtime_destination = [&](const std::filesystem::path& executable) {
        if (package_spec) {
            const auto& spec = *package_spec;
            if (spec.is_object() && spec.contains("execution") && spec["execution"].is_object()) {
                const auto entrypoint = spec["execution"].value("entrypoint", std::string{});
                const auto destination = io::path_from_utf8(entrypoint);
                if (!entrypoint.empty() && !unsafe_relative_path(destination)) return destination;
            }
        }
        return std::filesystem::path("runtime") / executable.filename();
    };

    auto explicitly_supplied = [&](const std::filesystem::path& executable) {
        const auto destination = runtime_destination(executable);
        return std::any_of(
            options.additional_files.begin(), options.additional_files.end(),
            [&](const GeneratedFile& file) { return file.relative_path == destination; });
    };

    auto packaged_stub = [&](const PluginStubDescriptor& descriptor) {
        auto parsed_body = plugin_stub_body(descriptor);
        if (!parsed_body.ok()) throw std::invalid_argument(parsed_body.status().message());
        auto body = std::move(parsed_body).value();
        const auto executable = io::path_from_utf8(descriptor.entrypoint);
        std::error_code ec;
        if (body.is_object() && (explicitly_supplied(executable) ||
                                 (std::filesystem::is_regular_file(executable, ec) && !ec))) {
            body["executable"] = rel_string(runtime_destination(executable));
        }
        return body.dump();
    };

    for (const auto& descriptor : package.stubs.descriptors) {
        const auto relative_path = generated_stub_relative_path(descriptor);
        if (descriptor.target == PluginStubTarget::kCppSdk) {
            std::string source;
            source += "#pragma once\n";
            source += "#include <openocean/plugin/sdk.hpp>\n\n";
            source += "namespace openocean::generated_plugin {\n";
            source +=
                "inline constexpr const char* kPluginId = \"" + descriptor.plugin_id + "\";\n";
            source += "inline constexpr const char* kPluginVersion = \"" +
                      descriptor.plugin_version + "\";\n";
            source += "}  // namespace openocean::generated_plugin\n";
            files.push_back(
                GeneratedFile{GeneratedFileKind::kCppStub, relative_path, std::move(source)});
        } else if (descriptor.target == PluginStubTarget::kPythonPydantic) {
            auto parsed_body = plugin_stub_body(descriptor);
            if (!parsed_body.ok()) throw std::invalid_argument(parsed_body.status().message());
            const auto body = std::move(parsed_body).value();
            std::string source;
            if (body.is_object() && body.contains("class_source") &&
                body["class_source"].is_string()) {
                source = body["class_source"].get<std::string>();
            } else {
                source = "# invalid pydantic descriptor\n";
            }
            files.push_back(
                GeneratedFile{GeneratedFileKind::kPythonStub, relative_path, std::move(source)});
        } else if (descriptor.target == PluginStubTarget::kCommandExecutable) {
            files.push_back(GeneratedFile{GeneratedFileKind::kCommandStub, relative_path,
                                          packaged_stub(descriptor)});
            const auto executable = io::path_from_utf8(descriptor.entrypoint);
            std::error_code ec;
            if (!executable.empty() && !explicitly_supplied(executable) &&
                std::filesystem::is_regular_file(executable, ec) && !ec &&
                !unsafe_relative_path(executable.filename())) {
                files.push_back(GeneratedFile{GeneratedFileKind::kRuntimeBinary,
                                              runtime_destination(executable),
                                              read_binary_file_content(executable)});
            }
        } else if (descriptor.target == PluginStubTarget::kProcessWorker) {
            files.push_back(GeneratedFile{GeneratedFileKind::kProcessWorkerStub, relative_path,
                                          packaged_stub(descriptor)});
            const auto executable = io::path_from_utf8(descriptor.entrypoint);
            std::error_code ec;
            if (!executable.empty() && !explicitly_supplied(executable) &&
                std::filesystem::is_regular_file(executable, ec) && !ec &&
                !unsafe_relative_path(executable.filename())) {
                files.push_back(GeneratedFile{GeneratedFileKind::kRuntimeBinary,
                                              runtime_destination(executable),
                                              read_binary_file_content(executable)});
            }
        }
    }

    if (!package.license_text.empty()) {
        files.push_back(
            GeneratedFile{GeneratedFileKind::kLicense, "LICENSE.txt", package.license_text});
    }

    if (package_spec) {
        files.push_back(GeneratedFile{GeneratedFileKind::kPackageSpec, "package-spec.json",
                                      package_spec->dump()});
    }

    if (options.include_samples && !package.spec.nodes.empty()) {
        const auto& node = package.spec.nodes.front();
        auto graph = sample_graph_for(package.spec, node);
        files.push_back(GeneratedFile{GeneratedFileKind::kSampleGraph,
                                      std::filesystem::path("samples") / "graph.json",
                                      graph.dump()});
    }

    if (options.include_samples && !package.spec.payloads.empty()) {
        const auto& payload = package.spec.payloads.front();
        auto sample = sample_payload_for(payload);
        files.push_back(GeneratedFile{GeneratedFileKind::kSamplePayload,
                                      std::filesystem::path("samples") / "input.json",
                                      sample.dump()});
        files.push_back(GeneratedFile{GeneratedFileKind::kSamplePayload,
                                      std::filesystem::path("samples") / "test_payload.json",
                                      sample.dump()});
    }

    if (package.sdk_log.enabled) {
        files.push_back(GeneratedFile{GeneratedFileKind::kDeveloperLog,
                                      std::filesystem::path("logs") / "README.md",
                                      sdk_log_readme(package)});
        files.push_back(GeneratedFile{GeneratedFileKind::kDeveloperLog,
                                      std::filesystem::path("logs") / "openocean_sdk.log.example",
                                      sdk_log_example(package)});
    }

    if (package.certification_fault_fixture.has_value()) {
        files.push_back(GeneratedFile{
            GeneratedFileKind::kManifestJson,
            std::filesystem::path(kCertificationFaultFixturePath),
            certification_fault_fixture_to_json(*package.certification_fault_fixture).dump(),
        });
    }

    files.insert(files.end(), options.additional_files.begin(), options.additional_files.end());

    return files;
}

}  // namespace openocean::plugin
