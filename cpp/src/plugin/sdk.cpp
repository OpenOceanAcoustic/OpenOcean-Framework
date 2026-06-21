#include "openocean/plugin/sdk.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace openocean::plugin {

namespace {

using OrderedJson = nlohmann::ordered_json;

[[nodiscard]] std::string owned(std::string_view value) {
    return std::string(value);
}

void add_error(contracts::ContractValidationResult& result,
               std::string code,
               std::string message,
               std::string field_path,
               std::string suggestion = {}) {
    result.add_error(std::move(code),
                     std::move(message),
                     std::move(field_path),
                     std::move(suggestion));
}

[[nodiscard]] std::vector<EditorFieldSpec> stable_fields(
    const EditorPayloadSpec& payload) {
    auto fields = payload.fields;
    std::stable_sort(fields.begin(), fields.end(), [](const auto& lhs,
                                                      const auto& rhs) {
        return lhs.display_order < rhs.display_order;
    });
    return fields;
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
    j["default_value"] = field.default_value;
    j["unit"] = field.unit;
    if (field.min) j["min"] = *field.min;
    if (field.max) j["max"] = *field.max;
    j["enum_values"] = field.enum_values;
    j["shape"] = field.shape;
    j["semantic_tags"] = field.semantic_tags;
    j["description"] = field.description;
    return j;
}

[[nodiscard]] std::string pydantic_class_source(const EditorPayloadSpec& payload,
                                                const std::string& class_name) {
    std::string source;
    source += "from pydantic import BaseModel, Field\n\n";
    source += "class " + class_name + "(BaseModel):\n";
    const auto fields = stable_fields(payload);
    if (fields.empty()) {
        source += "    pass\n";
        return source;
    }
    for (const auto& field : fields) {
        const auto type = python_type_for(field.type);
        source += "    " + field.id + ": " + type;
        if (!field.required) source += " | None";
        source += " = Field(";
        if (field.required) {
            source += "...";
        } else if (!field.default_value.empty()) {
            source += "default=" + field.default_value;
        } else {
            source += "default=None";
        }
        source += ", description=\"" + field.description + "\")\n";
    }
    return source;
}

[[nodiscard]] OrderedJson node_json(const EditorNodeSpec& node) {
    OrderedJson j;
    j["id"] = node.id;
    j["display_name"] = node.display_name;
    j["domain_role"] = owned(to_string(node.domain_role));
    j["parameter_schema_ids"] = node.parameter_schema_ids;
    j["input_schema_ids"] = node.input_schema_ids;
    j["output_schema_ids"] = node.output_schema_ids;
    return j;
}

[[nodiscard]] const compiler::PlanPinContract* find_pin(
    const std::vector<compiler::PlanPinContract>& pins,
    std::string_view pin_id) noexcept {
    const auto it = std::find_if(pins.begin(), pins.end(), [&](const auto& pin) {
        return pin.pin_id == pin_id;
    });
    return it == pins.end() ? nullptr : &(*it);
}

[[nodiscard]] Status sdk_error(ErrorCode code,
                               std::string message,
                               const compiler::PlanNode& node,
                               std::string pin_id,
                               std::string field_path,
                               std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "plugin.sdk",
                         node.node_id,
                         std::move(pin_id),
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] double required_number(const nlohmann::json& object,
                                     std::string_view field,
                                     const compiler::PlanNode& node) {
    const auto it = object.find(std::string(field));
    if (it == object.end() || !it->is_number()) {
        auto status = sdk_error(ErrorCode::kTypeMismatch,
                                "arithmetic payload field is missing or not numeric",
                                node,
                                owned(kArithmeticInputPinId),
                                "payload." + owned(field),
                                "Write a JSON object with numeric lhs and rhs fields.");
        throw std::runtime_error(status.message());
    }
    return it->get<double>();
}

[[nodiscard]] runtime::RunContext::DataPayload bytes_from_json(
    const OrderedJson& json) {
    const auto text = json.dump();
    return runtime::RunContext::DataPayload(text.begin(), text.end());
}

[[nodiscard]] EditorPayloadSpec arithmetic_request_payload() {
    EditorFieldSpec lhs;
    lhs.id = "lhs";
    lhs.display_name = "Left";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    lhs.unit = "1";
    lhs.description = "Left operand for the arithmetic example.";
    lhs.display_order = 1;

    EditorFieldSpec rhs;
    rhs.id = "rhs";
    rhs.display_name = "Right";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    rhs.unit = "1";
    rhs.description = "Right operand for the arithmetic example.";
    rhs.display_order = 2;

    return SdkPayloadBuilder(owned(kArithmeticRequestSchemaId), "1")
        .description("Stable request payload for the M14 SDK arithmetic example.")
        .field(std::move(lhs))
        .field(std::move(rhs))
        .build();
}

[[nodiscard]] EditorPayloadSpec arithmetic_result_payload() {
    EditorFieldSpec sum;
    sum.id = "sum";
    sum.display_name = "Sum";
    sum.type = contracts::PayloadValueType::kFloat64;
    sum.required = true;
    sum.unit = "1";
    sum.description = "Computed sum for the arithmetic example.";
    sum.display_order = 1;

    return SdkPayloadBuilder(owned(kArithmeticResultSchemaId), "1")
        .description("Stable result payload for the M14 SDK arithmetic example.")
        .field(std::move(sum))
        .build();
}

[[nodiscard]] EditorNodeSpec arithmetic_node() {
    return SdkNodeBuilder(owned(kArithmeticExampleNodeId), "Arithmetic Sum")
        .domain_role(core::DomainRole::kControl)
        .input_schema(owned(kArithmeticRequestSchemaId))
        .output_schema(owned(kArithmeticResultSchemaId))
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}

}  // namespace

std::string_view to_string(PluginStubTarget target) noexcept {
    switch (target) {
    case PluginStubTarget::kCppSdk:
        return "cpp_sdk";
    case PluginStubTarget::kPythonPydantic:
        return "python_pydantic";
    case PluginStubTarget::kCommandExecutable:
        return "command_executable";
    case PluginStubTarget::kUnknown:
        return "unknown";
    }
    return "unknown";
}

PluginStubTarget plugin_stub_target_from_string(std::string_view text) noexcept {
    if (text == "cpp_sdk") return PluginStubTarget::kCppSdk;
    if (text == "python_pydantic") return PluginStubTarget::kPythonPydantic;
    if (text == "command_executable") return PluginStubTarget::kCommandExecutable;
    return PluginStubTarget::kUnknown;
}

bool PluginStubDescriptor::operator==(const PluginStubDescriptor& rhs) const noexcept {
    return target == rhs.target
        && name == rhs.name
        && plugin_id == rhs.plugin_id
        && plugin_version == rhs.plugin_version
        && manifest_node_id == rhs.manifest_node_id
        && schema_id == rhs.schema_id
        && schema_version == rhs.schema_version
        && entrypoint == rhs.entrypoint
        && transport == rhs.transport
        && protocol == rhs.protocol
        && body_json == rhs.body_json
        && field_order == rhs.field_order;
}

SdkPayloadBuilder::SdkPayloadBuilder(std::string schema_id,
                                     std::string schema_version) {
    spec_.schema_id = std::move(schema_id);
    spec_.schema_version = std::move(schema_version);
}

SdkPayloadBuilder& SdkPayloadBuilder::description(std::string value) {
    spec_.description = std::move(value);
    return *this;
}

SdkPayloadBuilder& SdkPayloadBuilder::field(EditorFieldSpec spec) {
    if (spec.display_name.empty()) spec.display_name = spec.id;
    spec_.fields.push_back(std::move(spec));
    return *this;
}

SdkPayloadBuilder& SdkPayloadBuilder::field(std::string id,
                                            contracts::PayloadValueType type,
                                            bool required,
                                            std::size_t display_order) {
    EditorFieldSpec spec;
    spec.id = std::move(id);
    spec.display_name = spec.id;
    spec.type = type;
    spec.required = required;
    spec.display_order = display_order;
    return field(std::move(spec));
}

EditorPayloadSpec SdkPayloadBuilder::build() const {
    return spec_;
}

SdkNodeBuilder::SdkNodeBuilder(std::string id, std::string display_name) {
    spec_.id = std::move(id);
    spec_.display_name = std::move(display_name);
    spec_.input_modes.clear();
    spec_.streaming_modes.clear();
}

SdkNodeBuilder& SdkNodeBuilder::domain_role(core::DomainRole role) {
    spec_.domain_role = role;
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::parameter_schema(std::string schema_id) {
    spec_.parameter_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::input_schema(std::string schema_id) {
    spec_.input_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::output_schema(std::string schema_id) {
    spec_.output_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::input_mode(InputMode mode) {
    spec_.input_modes.push_back(mode);
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::streaming_mode(StreamingMode mode) {
    spec_.streaming_modes.push_back(mode);
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::provided_capabilities(core::Capability capabilities) {
    spec_.provided_capabilities = capabilities;
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::required_capabilities(core::Capability capabilities) {
    spec_.required_capabilities = capabilities;
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::physical_assumption(PhysicalAssumption assumption) {
    spec_.physical_assumption = std::move(assumption);
    return *this;
}

EditorNodeSpec SdkNodeBuilder::build() const {
    return spec_;
}

PluginSdkBuilder::PluginSdkBuilder(std::string plugin_id,
                                   std::string name,
                                   std::string version) {
    spec_.plugin_id = std::move(plugin_id);
    spec_.name = std::move(name);
    spec_.version = std::move(version);
}

PluginSdkBuilder& PluginSdkBuilder::abi_version(std::string value) {
    spec_.abi_version = std::move(value);
    return *this;
}

PluginSdkBuilder& PluginSdkBuilder::runtime_requirement(RuntimeRequirement requirement) {
    spec_.runtime_requirements.push_back(std::move(requirement));
    return *this;
}

PluginSdkBuilder& PluginSdkBuilder::payload(EditorPayloadSpec payload) {
    spec_.payloads.push_back(std::move(payload));
    return *this;
}

PluginSdkBuilder& PluginSdkBuilder::node(EditorNodeSpec node) {
    spec_.nodes.push_back(std::move(node));
    return *this;
}

EditorPluginSpec PluginSdkBuilder::build() const {
    return spec_;
}

contracts::ContractValidationResult validate_stub_package(
    const PluginStubPackage& package) {
    contracts::ContractValidationResult result = package.validation;
    if (package.descriptors.empty()) {
        add_error(result,
                  "OO-SDK-STUB-001",
                  "stub package must contain at least one descriptor",
                  "descriptors",
                  "Generate SDK, Python, or command descriptors before publishing a plugin package.");
        return result;
    }

    std::set<std::string> names;
    for (std::size_t index = 0; index < package.descriptors.size(); ++index) {
        const auto& descriptor = package.descriptors[index];
        const auto base = "descriptors[" + std::to_string(index) + "]";

        if (descriptor.target == PluginStubTarget::kUnknown) {
            add_error(result,
                      "OO-SDK-STUB-002",
                      "stub target is unknown",
                      base + ".target",
                      "Use cpp_sdk, python_pydantic, or command_executable.");
        }
        if (descriptor.name.empty()) {
            add_error(result,
                      "OO-SDK-STUB-003",
                      "stub descriptor name is required",
                      base + ".name",
                      "Give every generated stub a stable name.");
        } else if (!names.insert(descriptor.name).second) {
            add_error(result,
                      "OO-SDK-STUB-004",
                      "duplicate stub descriptor name: " + descriptor.name,
                      base + ".name",
                      "Use unique descriptor names inside one package.");
        }
        if (descriptor.plugin_id.empty()) {
            add_error(result,
                      "OO-SDK-STUB-005",
                      "stub descriptor plugin_id is required",
                      base + ".plugin_id",
                      "Copy plugin_id from the exported plugin spec.");
        }
        if (descriptor.plugin_version.empty()) {
            add_error(result,
                      "OO-SDK-STUB-006",
                      "stub descriptor plugin_version is required",
                      base + ".plugin_version",
                      "Copy plugin version from the exported plugin spec.");
        }
        if (descriptor.entrypoint.empty()) {
            add_error(result,
                      "OO-SDK-STUB-007",
                      "stub descriptor entrypoint is required",
                      base + ".entrypoint",
                      "Declare the generated class, factory, or executable token.");
        }
        if (descriptor.body_json.empty()) {
            add_error(result,
                      "OO-SDK-STUB-008",
                      "stub descriptor body_json is required",
                      base + ".body_json",
                      "Generate ordered JSON metadata for editor and SDK audit.");
        } else {
            const auto parsed = OrderedJson::parse(descriptor.body_json, nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object()) {
                add_error(result,
                          "OO-SDK-STUB-009",
                          "stub descriptor body_json must be a JSON object",
                          base + ".body_json",
                          "Serialize stub metadata as a JSON object.");
            }
        }
        if (descriptor.target == PluginStubTarget::kPythonPydantic) {
            if (descriptor.schema_id.empty() || descriptor.schema_version.empty()) {
                add_error(result,
                          "OO-SDK-STUB-010",
                          "python payload stub requires schema_id and schema_version",
                          base + ".schema_id",
                          "Bind generated Pydantic classes to a payload schema contract.");
            }
            if (descriptor.field_order.empty()) {
                add_error(result,
                          "OO-SDK-STUB-011",
                          "python payload stub requires ordered field metadata",
                          base + ".field_order",
                          "Keep editor display order stable in generated stubs.");
            }
        }
        if (descriptor.target == PluginStubTarget::kCommandExecutable &&
            descriptor.manifest_node_id.empty()) {
            add_error(result,
                      "OO-SDK-STUB-012",
                      "command executable stub requires manifest_node_id",
                      base + ".manifest_node_id",
                      "Bind the executable contract to the node it implements.");
        }
    }
    return result;
}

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
    descriptor.body_json = body.dump();
    return descriptor;
}

PluginStubDescriptor build_python_pydantic_stub_descriptor(
    const EditorPluginSpec& plugin,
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
    descriptor.body_json = body.dump();
    descriptor.field_order = std::move(order);
    return descriptor;
}

PluginStubDescriptor build_command_executable_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorNodeSpec& node,
    std::string executable_token) {
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kCommandExecutable));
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
    descriptor.body_json = body.dump();
    return descriptor;
}

PluginSdkPackage build_arithmetic_example_plugin_package() {
    auto request = arithmetic_request_payload();
    auto result = arithmetic_result_payload();
    auto node = arithmetic_node();

    PluginSdkPackage package;
    package.spec = PluginSdkBuilder(owned(kArithmeticExamplePluginId),
                                    "OpenOcean Arithmetic SDK Example",
                                    owned(kArithmeticExamplePluginVersion))
        .abi_version("m14")
        .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.14"})
        .payload(request)
        .payload(result)
        .node(node)
        .build();

    package.export_result = export_editor_plugin(package.spec);
    package.stubs.descriptors = {
        build_cpp_sdk_stub_descriptor(package.spec),
        build_python_pydantic_stub_descriptor(package.spec, request, "SumRequestPayload"),
        build_python_pydantic_stub_descriptor(package.spec, result, "SumResultPayload"),
        build_command_executable_stub_descriptor(package.spec,
                                                 node,
                                                 "${OPENOCEAN_PLUGIN_EXECUTABLE}"),
    };
    package.stubs.validation = validate_stub_package(package.stubs);
    return package;
}

compiler::ExecutionPlan arithmetic_example_execution_plan(std::string node_id) {
    if (node_id.empty()) node_id = "arithmetic_sum";

    compiler::PlanNode node;
    node.node_id = node_id;
    node.manifest_node_id = owned(kArithmeticExampleNodeId);
    node.plugin_id = owned(kArithmeticExamplePluginId);
    node.contract_version = 1;
    node.adapter_id = "openocean.sdk.arithmetic.v1";
    node.input_mode = owned(to_string(InputMode::kMemory));
    node.streaming_mode = owned(to_string(StreamingMode::kNone));
    node.inputs.push_back({owned(kArithmeticInputPinId),
                           owned(kArithmeticRequestSchemaId),
                           1,
                           owned(kArithmeticRequestTypeId),
                           {},
                           {}});
    node.outputs.push_back({owned(kArithmeticOutputPinId),
                            owned(kArithmeticResultSchemaId),
                            1,
                            owned(kArithmeticResultTypeId),
                            {},
                            {}});

    compiler::ExecutionPlan plan;
    plan.id = "m14_arithmetic_runtime_sample";
    plan.graph_id = "m14_arithmetic_graph";
    plan.version = 1;
    plan.nodes = {std::move(node)};
    plan.topological_order = {node_id};
    return plan;
}

runtime::RunContext::DataPayload arithmetic_example_input_payload(double lhs,
                                                                  double rhs) {
    OrderedJson json;
    json["lhs"] = lhs;
    json["rhs"] = rhs;
    return bytes_from_json(json);
}

Status install_arithmetic_example_executor(runtime::NodeExecutorRegistry& registry) {
    const auto executor = [](const compiler::PlanNode& node,
                             runtime::RunContext& ctx) {
        const auto* input = find_pin(node.inputs, kArithmeticInputPinId);
        const auto* output = find_pin(node.outputs, kArithmeticOutputPinId);
        if (input == nullptr) {
            auto status = sdk_error(ErrorCode::kInvalidArgument,
                                    "arithmetic node is missing input pin",
                                    node,
                                    owned(kArithmeticInputPinId),
                                    "inputs",
                                    "Declare the SDK arithmetic input pin in the ExecutionPlan.");
            throw std::runtime_error(status.message());
        }
        if (output == nullptr) {
            auto status = sdk_error(ErrorCode::kInvalidArgument,
                                    "arithmetic node is missing output pin",
                                    node,
                                    owned(kArithmeticOutputPinId),
                                    "outputs",
                                    "Declare the SDK arithmetic output pin in the ExecutionPlan.");
            throw std::runtime_error(status.message());
        }
        if (!ctx.has_data(node.node_id,
                          input->pin_id,
                          input->schema_id,
                          input->type_id)) {
            auto status = sdk_error(ErrorCode::kMissingDependency,
                                    "arithmetic node input payload is missing",
                                    node,
                                    input->pin_id,
                                    "data.input",
                                    "Provide a JSON request payload before running the SDK sample.");
            throw std::runtime_error(status.message());
        }

        const auto payload = ctx.get_data(node.node_id,
                                          input->pin_id,
                                          input->schema_id,
                                          input->type_id);
        const auto text = std::string(payload.begin(), payload.end());
        const auto parsed = nlohmann::json::parse(text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            auto status = sdk_error(ErrorCode::kJsonSyntax,
                                    "arithmetic node input payload is not a JSON object",
                                    node,
                                    input->pin_id,
                                    "payload",
                                    "Write a UTF-8 JSON object with lhs and rhs numeric fields.");
            throw std::runtime_error(status.message());
        }

        const auto lhs = required_number(parsed, "lhs", node);
        const auto rhs = required_number(parsed, "rhs", node);
        OrderedJson result;
        result["sum"] = lhs + rhs;
        ctx.put_data(node.node_id,
                     output->pin_id,
                     output->schema_id,
                     output->type_id,
                     bytes_from_json(result));
        ctx.merge_node_provenance_attributes(
            node.node_id,
            std::map<std::string, std::string>{
                {"plugin.id", owned(kArithmeticExamplePluginId)},
                {"plugin.version", owned(kArithmeticExamplePluginVersion)},
                {"manifest_node_id", owned(kArithmeticExampleNodeId)},
                {"sdk.target", owned(to_string(PluginStubTarget::kCppSdk))},
                {"input.schema_id", input->schema_id},
                {"input.schema_version", "1"},
                {"output.schema_id", output->schema_id},
                {"output.schema_version", "1"},
            });
    };

    if (!registry.register_executor(owned(kArithmeticExampleNodeId), executor)) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "arithmetic SDK executor is already registered",
                             "plugin.sdk",
                             {},
                             {},
                             "manifest_node_id",
                             "Register each SDK executor once per NodeExecutorRegistry.");
    }
    return Status::Ok();
}

}  // namespace openocean::plugin
