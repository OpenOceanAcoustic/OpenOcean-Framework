#include "openocean/nodes/builtin_nodes.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace openocean::nodes {

namespace {

constexpr auto kPluginId = "openocean.builtin";
constexpr auto kSchemaValue = "BuiltinValue";
constexpr auto kSchemaParameters = "BuiltinParameters";
constexpr auto kSchemaData = "BuiltinData";
constexpr auto kSchemaUnitValue = "BuiltinUnitValue";
constexpr auto kSchemaSinkSummary = "BuiltinSinkSummary";

constexpr auto kTypeValue = "builtin.value";
constexpr auto kTypeParameters = "builtin.parameters";
constexpr auto kTypeData = "builtin.data";
constexpr auto kTypeSinkSummary = "builtin.sink_summary";
constexpr auto kTypeUnitM = "builtin.unit_value.m";
constexpr auto kTypeUnitKm = "builtin.unit_value.km";
constexpr auto kTypeUnitS = "builtin.unit_value.s";
constexpr auto kTypeUnitMs = "builtin.unit_value.ms";
constexpr auto kTypeUnitHz = "builtin.unit_value.hz";
constexpr auto kTypeUnitKHz = "builtin.unit_value.khz";
constexpr auto kTypeUnitPa = "builtin.unit_value.pa";
constexpr auto kTypeUnitUPa = "builtin.unit_value.upa";
constexpr auto kTypeUnitDb = "builtin.unit_value.db";
constexpr auto kTypeUnitDeg = "builtin.unit_value.deg";

constexpr auto kConstantId = "Builtin.Constant";
constexpr auto kParameterMergeId = "Builtin.ParameterMerge";
constexpr auto kParameterMapId = "Builtin.ParameterMap";
constexpr auto kUnitConvertId = "Builtin.UnitConvert";
constexpr auto kDataLoadId = "Builtin.DataLoad";
constexpr auto kDataSaveId = "Builtin.DataSave";
constexpr auto kValueNumberId = "Builtin.Value.Number";
constexpr auto kValueStringId = "Builtin.Value.String";
constexpr auto kValueBoolId = "Builtin.Value.Bool";
constexpr auto kValueEnumId = "Builtin.Value.Enum";
constexpr auto kValueJsonId = "Builtin.Value.Json";
constexpr auto kValueArrayId = "Builtin.Value.Array";
constexpr auto kValueFilePathId = "Builtin.Value.FilePath";
constexpr auto kSinkSaveJsonId = "Builtin.Sink.SaveJson";
constexpr auto kSinkSaveArtifactId = "Builtin.Sink.SaveArtifact";
constexpr auto kSinkPlotPreviewId = "Builtin.Sink.PlotPreview";

[[nodiscard]] BuiltinNodeDescriptor make_descriptor(std::string manifest_node_id,
                                                    std::string display_name,
                                                    std::vector<std::string> input_pins,
                                                    std::vector<std::string> output_pins) {
    BuiltinNodeDescriptor result;
    result.manifest_node_id = std::move(manifest_node_id);
    result.display_name = std::move(display_name);
    result.input_pins = std::move(input_pins);
    result.output_pins = std::move(output_pins);
    return result;
}

[[nodiscard]] const compiler::PlanPinContract* find_contract(
    const std::vector<compiler::PlanPinContract>& pins,
    std::string_view pin_id) noexcept {
    const auto it = std::find_if(pins.begin(), pins.end(), [&](const compiler::PlanPinContract& pin) {
        return pin.pin_id == pin_id;
    });
    return it == pins.end() ? nullptr : &(*it);
}

[[nodiscard]] bool valid_contract(const compiler::PlanPinContract& pin) noexcept {
    return !pin.pin_id.empty() && !pin.schema_id.empty() && !pin.type_id.empty() &&
           pin.contract_version > 0;
}

[[nodiscard]] bool schema_is_allowed(std::string_view schema_id,
                                     std::initializer_list<std::string_view> allowed) noexcept {
    return std::any_of(allowed.begin(), allowed.end(), [&](std::string_view candidate) {
        return schema_id == candidate;
    });
}

[[nodiscard]] BuiltinNodeResult invalid_contract(const compiler::PlanNode& node,
                                                 std::string pin_id,
                                                 std::string field_path) {
    return BuiltinNodeResult::failure(
        "OO-NODES-CONTRACT-001",
        "node pin contract is incomplete",
        node.node_id,
        std::move(pin_id),
        std::move(field_path),
        "Regenerate the ExecutionPlan from GraphCompiler with canonical Schema and PinType ids.");
}

[[nodiscard]] BuiltinNodeResult require_allowed_schema(
    const compiler::PlanNode& node,
    const compiler::PlanPinContract& pin,
    std::string field_path,
    std::initializer_list<std::string_view> allowed) {
    if (schema_is_allowed(pin.schema_id, allowed)) return BuiltinNodeResult::success();
    return BuiltinNodeResult::failure(
        "OO-NODES-CONTRACT-005",
        "pin schema is not allowed for this builtin node",
        node.node_id,
        pin.pin_id,
        std::move(field_path),
        "Use a schema declared by the builtin node manifest for this node kind.");
}

[[nodiscard]] BuiltinNodeResult require_output(const compiler::PlanNode& node,
                                               std::string_view pin_id,
                                               const compiler::PlanPinContract*& output) {
    output = find_contract(node.outputs, pin_id);
    if (output == nullptr) {
        return BuiltinNodeResult::failure("OO-NODES-CONTRACT-002",
                                          "required output pin is missing",
                                          node.node_id,
                                          std::string(pin_id),
                                          "outputs",
                                          "Declare the builtin output pin in the Blueprint node.");
    }
    if (!valid_contract(*output)) {
        return invalid_contract(node, std::string(pin_id), "outputs." + std::string(pin_id));
    }
    return BuiltinNodeResult::success();
}

[[nodiscard]] BuiltinNodeResult require_input(const compiler::PlanNode& node,
                                              std::string_view pin_id,
                                              const compiler::PlanPinContract*& input) {
    input = find_contract(node.inputs, pin_id);
    if (input == nullptr) {
        return BuiltinNodeResult::failure("OO-NODES-CONTRACT-003",
                                          "required input pin is missing",
                                          node.node_id,
                                          std::string(pin_id),
                                          "inputs",
                                          "Declare the builtin input pin in the Blueprint node.");
    }
    if (!valid_contract(*input)) {
        return invalid_contract(node, std::string(pin_id), "inputs." + std::string(pin_id));
    }
    return BuiltinNodeResult::success();
}

[[nodiscard]] std::optional<runtime::DataInputBinding> binding_for(runtime::RunContext& context,
                                                                   const compiler::PlanNode& node,
                                                                   std::string_view pin_id,
                                                                   BuiltinNodeResult& error) {
    std::optional<runtime::DataInputBinding> found;
    const auto bindings = context.data_input_bindings(node.node_id);
    for (const auto& binding : bindings) {
        if (binding.target_pin_id != pin_id) continue;
        if (found.has_value()) {
            error = BuiltinNodeResult::failure("OO-NODES-INPUT-002",
                                               "input pin has multiple upstream data bindings",
                                               node.node_id,
                                               std::string(pin_id),
                                               "edges",
                                               "Insert an explicit merge node or keep one data source per input pin.");
            return std::nullopt;
        }
        found = binding;
    }
    if (!found.has_value()) {
        error = BuiltinNodeResult::failure("OO-NODES-INPUT-001",
                                           "input pin has no upstream data binding",
                                           node.node_id,
                                           std::string(pin_id),
                                           "edges",
                                           "Connect the required input pin before executing the graph.");
        return std::nullopt;
    }
    return found;
}

[[nodiscard]] BuiltinNodeResult read_input_payload(runtime::RunContext& context,
                                                   const compiler::PlanNode& node,
                                                   std::string_view pin_id,
                                                   const BuiltinRuntimeOptions& options,
                                                   DataPayload& payload) {
    const compiler::PlanPinContract* input = nullptr;
    auto status = require_input(node, pin_id, input);
    if (!status.ok) return status;

    BuiltinNodeResult binding_error;
    const auto binding = binding_for(context, node, pin_id, binding_error);
    if (!binding.has_value()) return binding_error;
    if (context.has_data(node.node_id, std::string(pin_id), input->schema_id, input->type_id)) {
        payload = context.get_data(node.node_id, std::string(pin_id), input->schema_id, input->type_id);
        if (payload.size() > options.max_payload_bytes) {
            return BuiltinNodeResult::failure("OO-NODES-PAYLOAD-001",
                                              "input payload exceeds builtin payload limit",
                                              node.node_id,
                                              std::string(pin_id),
                                              "payload",
                                              "Reduce payload size or raise BuiltinRuntimeOptions::max_payload_bytes.");
        }
        return BuiltinNodeResult::success();
    }
    if (!context.has_data(binding->source_node_id,
                          binding->source_pin_id,
                          binding->schema_id,
                          binding->source_type_id)) {
        return BuiltinNodeResult::failure("OO-NODES-INPUT-003",
                                          "upstream payload is missing",
                                          node.node_id,
                                          std::string(pin_id),
                                          "data",
                                          "Ensure the upstream node writes the contracted output payload.");
    }
    payload = context.get_data(binding->source_node_id,
                               binding->source_pin_id,
                               binding->schema_id,
                               binding->source_type_id);
    if (payload.size() > options.max_payload_bytes) {
        return BuiltinNodeResult::failure("OO-NODES-PAYLOAD-001",
                                          "input payload exceeds builtin payload limit",
                                          node.node_id,
                                          std::string(pin_id),
                                          "payload",
                                          "Reduce payload size or raise BuiltinRuntimeOptions::max_payload_bytes.");
    }
    if (binding->target_type_id != input->type_id) {
        return BuiltinNodeResult::failure("OO-NODES-CONTRACT-004",
                                          "input binding target type does not match plan pin contract",
                                          node.node_id,
                                          std::string(pin_id),
                                          "type_id",
                                          "Regenerate the ExecutionPlan from GraphCompiler.");
    }
    return BuiltinNodeResult::success();
}

[[nodiscard]] std::string payload_text(const DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

[[nodiscard]] DataPayload payload_bytes(std::string_view text) {
    return DataPayload(text.begin(), text.end());
}

[[nodiscard]] BuiltinNodeResult parse_json_payload(const DataPayload& payload,
                                                   const compiler::PlanNode& node,
                                                   std::string pin_id,
                                                   std::string code,
                                                   nlohmann::json& out) {
    auto parsed = nlohmann::json::parse(payload_text(payload), nullptr, false);
    if (parsed.is_discarded()) {
        return BuiltinNodeResult::failure(std::move(code),
                                          "payload is not valid JSON",
                                          node.node_id,
                                          std::move(pin_id),
                                          "payload",
                                          "Write a UTF-8 JSON object payload for builtin nodes.");
    }
    out = std::move(parsed);
    return BuiltinNodeResult::success();
}

[[nodiscard]] BuiltinNodeResult write_output(runtime::RunContext& context,
                                             const compiler::PlanNode& node,
                                             std::string_view pin_id,
                                             const BuiltinRuntimeOptions& options,
                                             DataPayload payload) {
    const compiler::PlanPinContract* output = nullptr;
    auto status = require_output(node, pin_id, output);
    if (!status.ok) return status;
    if (payload.size() > options.max_payload_bytes) {
        return BuiltinNodeResult::failure("OO-NODES-PAYLOAD-002",
                                          "output payload exceeds builtin payload limit",
                                          node.node_id,
                                          std::string(pin_id),
                                          "payload",
                                          "Reduce payload size or raise BuiltinRuntimeOptions::max_payload_bytes.");
    }
    context.put_data(node.node_id, output->pin_id, output->schema_id, output->type_id, std::move(payload));
    return BuiltinNodeResult::success();
}

[[nodiscard]] bool has_parent_traversal(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const std::filesystem::path& part) {
        return part == "..";
    });
}

[[nodiscard]] BuiltinNodeResult validate_path(const compiler::PlanNode& node,
                                              const std::filesystem::path& path,
                                              std::string code,
                                              std::string field_path,
                                              const BuiltinRuntimeOptions& options) {
    if (path.empty()) {
        return BuiltinNodeResult::failure(std::move(code),
                                          "filesystem path is empty",
                                          node.node_id,
                                          {},
                                          std::move(field_path),
                                          "Configure a non-empty path for this builtin node.");
    }
    if (!options.allow_path_traversal && has_parent_traversal(path)) {
        return BuiltinNodeResult::failure(std::move(code),
                                          "filesystem path contains parent traversal",
                                          node.node_id,
                                          {},
                                          std::move(field_path),
                                          "Use a normalized path inside the intended workspace.");
    }
    return BuiltinNodeResult::success();
}

struct UnitInfo {
    std::string canonical;
    std::string dimension;
    double to_base = 1.0;
};

[[nodiscard]] std::optional<UnitInfo> unit_info(std::string_view unit) {
    if (unit == "m") return UnitInfo{"m", "length", 1.0};
    if (unit == "km") return UnitInfo{"km", "length", 1000.0};
    if (unit == "s") return UnitInfo{"s", "time", 1.0};
    if (unit == "ms") return UnitInfo{"ms", "time", 0.001};
    if (unit == "Hz") return UnitInfo{"Hz", "frequency", 1.0};
    if (unit == "kHz") return UnitInfo{"kHz", "frequency", 1000.0};
    if (unit == "Pa") return UnitInfo{"Pa", "pressure", 1.0};
    if (unit == "uPa") return UnitInfo{"uPa", "pressure", 0.000001};
    if (unit == "dB") return UnitInfo{"dB", "level", 1.0};
    if (unit == "deg") return UnitInfo{"deg", "angle", 1.0};
    return std::nullopt;
}

[[nodiscard]] std::string type_id_for_unit(std::string_view unit) {
    if (unit == "m") return kTypeUnitM;
    if (unit == "km") return kTypeUnitKm;
    if (unit == "s") return kTypeUnitS;
    if (unit == "ms") return kTypeUnitMs;
    if (unit == "Hz") return kTypeUnitHz;
    if (unit == "kHz") return kTypeUnitKHz;
    if (unit == "Pa") return kTypeUnitPa;
    if (unit == "uPa") return kTypeUnitUPa;
    if (unit == "dB") return kTypeUnitDb;
    if (unit == "deg") return kTypeUnitDeg;
    return {};
}

[[nodiscard]] plugin::NodeManifest node_manifest(std::string id,
                                                 std::string display_name,
                                                 core::DomainRole role,
                                                 std::vector<std::string> input_schemas,
                                                 std::vector<std::string> output_schemas,
                                                 std::vector<plugin::InputMode> input_modes =
                                                     {plugin::InputMode::kMemory}) {
    plugin::NodeManifest manifest;
    manifest.id = std::move(id);
    manifest.display_name = std::move(display_name);
    manifest.domain_role = role;
    manifest.input_schemas = std::move(input_schemas);
    manifest.output_schemas = std::move(output_schemas);
    manifest.input_modes = std::move(input_modes);
    manifest.streaming_modes = {plugin::StreamingMode::kNone};
    return manifest;
}

[[nodiscard]] schema::Field field(std::string name,
                                  schema::FieldType type,
                                  bool required,
                                  std::string unit = {}) {
    schema::Field result;
    result.name = std::move(name);
    result.type = type;
    result.required = required;
    result.unit = std::move(unit);
    return result;
}

[[nodiscard]] types::PinType pin_type(std::string id,
                                      std::string schema_id,
                                      std::string unit = {}) {
    types::PinType type;
    type.id = std::move(id);
    type.schema_id = std::move(schema_id);
    type.contract_version = 1;
    type.role = core::DomainRole::kProcessing;
    if (!unit.empty()) {
        type.unit.unit_id = std::move(unit);
        type.unit.required = true;
    }
    return type;
}

class ConstantNode final : public BuiltinNode {
public:
    ConstantNode() : descriptor_(make_descriptor(kConstantId, "Constant", {}, {"value"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* output = nullptr;
        auto status = require_output(node, "value", output);
        if (!status.ok) return status;
        status = require_allowed_schema(node,
                                        *output,
                                        "outputs.value.schema_id",
                                        {kSchemaValue, kSchemaParameters, kSchemaData, kSchemaUnitValue});
        if (!status.ok) return status;

        const auto payload_it = options.constant_payloads.find(node.node_id);
        if (payload_it == options.constant_payloads.end()) {
            return BuiltinNodeResult::failure("OO-NODES-CONSTANT-001",
                                              "constant payload is not configured",
                                              node.node_id,
                                              "value",
                                              "constant_payloads",
                                              "Set BuiltinRuntimeOptions::constant_payloads for this node id.");
        }
        return write_output(context, node, "value", options, payload_it->second);
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

enum class ValueControlKind {
    kNumber,
    kString,
    kBool,
    kEnum,
    kJson,
    kArray,
    kFilePath,
};

[[nodiscard]] BuiltinNodeResult validate_value_control_payload(const compiler::PlanNode& node,
                                                               ValueControlKind kind,
                                                               const nlohmann::json& payload,
                                                               const BuiltinRuntimeOptions& options) {
    if (!payload.is_object() || !payload.contains("value")) {
        return BuiltinNodeResult::failure("OO-NODES-VALUE-001",
                                          "value control payload must contain a value field",
                                          node.node_id,
                                          "value",
                                          "payload.value",
                                          "Configure the value control node with {\"value\": ...}.");
    }
    const auto& value = payload.at("value");
    switch (kind) {
        case ValueControlKind::kNumber:
            if (!value.is_number() || !std::isfinite(value.get<double>())) {
                return BuiltinNodeResult::failure("OO-NODES-VALUE-002",
                                                  "number control value must be finite",
                                                  node.node_id,
                                                  "value",
                                                  "payload.value",
                                                  "Use a finite numeric value.");
            }
            break;
        case ValueControlKind::kString:
            if (!value.is_string()) {
                return BuiltinNodeResult::failure("OO-NODES-VALUE-003",
                                                  "string control value must be a string",
                                                  node.node_id,
                                                  "value",
                                                  "payload.value",
                                                  "Use a JSON string value.");
            }
            break;
        case ValueControlKind::kBool:
            if (!value.is_boolean()) {
                return BuiltinNodeResult::failure("OO-NODES-VALUE-004",
                                                  "bool control value must be boolean",
                                                  node.node_id,
                                                  "value",
                                                  "payload.value",
                                                  "Use true or false.");
            }
            break;
        case ValueControlKind::kEnum:
            if (!value.is_string()) {
                return BuiltinNodeResult::failure("OO-NODES-VALUE-005",
                                                  "enum control value must be a string",
                                                  node.node_id,
                                                  "value",
                                                  "payload.value",
                                                  "Use one of the configured enum option strings.");
            }
            if (payload.contains("options")) {
                if (!payload.at("options").is_array()) {
                    return BuiltinNodeResult::failure("OO-NODES-VALUE-006",
                                                      "enum control options must be an array",
                                                      node.node_id,
                                                      "value",
                                                      "payload.options",
                                                      "Use an array of allowed enum strings.");
                }
                const auto selected = value.get<std::string>();
                const auto& options_json = payload.at("options");
                const bool allowed = std::any_of(options_json.begin(), options_json.end(),
                                                 [&](const nlohmann::json& item) {
                                                     return item.is_string() &&
                                                            item.get<std::string>() == selected;
                                                 });
                if (!allowed) {
                    return BuiltinNodeResult::failure("OO-NODES-VALUE-007",
                                                      "enum control value is not in allowed options",
                                                      node.node_id,
                                                      "value",
                                                      "payload.value",
                                                      "Choose a value from payload.options.");
                }
            }
            break;
        case ValueControlKind::kJson:
            break;
        case ValueControlKind::kArray:
            if (!value.is_array()) {
                return BuiltinNodeResult::failure("OO-NODES-VALUE-008",
                                                  "array control value must be an array",
                                                  node.node_id,
                                                  "value",
                                                  "payload.value",
                                                  "Use a JSON array value.");
            }
            break;
        case ValueControlKind::kFilePath:
            if (!value.is_string()) {
                return BuiltinNodeResult::failure("OO-NODES-VALUE-009",
                                                  "file path control value must be a string",
                                                  node.node_id,
                                                  "value",
                                                  "payload.value",
                                                  "Use a JSON string file path.");
            }
            if (auto path_status = validate_path(node,
                                                 std::filesystem::path(value.get<std::string>()),
                                                 "OO-NODES-VALUE-010",
                                                 "payload.value",
                                                 options);
                !path_status.ok) {
                return path_status;
            }
            break;
    }
    return BuiltinNodeResult::success();
}

class ValueControlNode final : public BuiltinNode {
public:
    ValueControlNode(std::string id, std::string display_name, ValueControlKind kind)
        : descriptor_(make_descriptor(std::move(id), std::move(display_name), {}, {"value"})),
          kind_(kind) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* output = nullptr;
        auto status = require_output(node, "value", output);
        if (!status.ok) return status;
        status = require_allowed_schema(node, *output, "outputs.value.schema_id", {kSchemaValue});
        if (!status.ok) return status;

        const auto payload_it = options.constant_payloads.find(node.node_id);
        if (payload_it == options.constant_payloads.end()) {
            return BuiltinNodeResult::failure("OO-NODES-VALUE-011",
                                              "value control payload is not configured",
                                              node.node_id,
                                              "value",
                                              "constant_payloads",
                                              "Set node payload JSON for this value control.");
        }
        nlohmann::json payload;
        status = parse_json_payload(payload_it->second, node, "value", "OO-NODES-VALUE-012", payload);
        if (!status.ok) return status;
        status = validate_value_control_payload(node, kind_, payload, options);
        if (!status.ok) return status;
        return write_output(context, node, "value", options, payload_bytes(payload.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
    ValueControlKind kind_;
};

class ParameterMergeNode final : public BuiltinNode {
public:
    ParameterMergeNode()
        : descriptor_(make_descriptor(kParameterMergeId, "Parameter Merge", {"left", "right"}, {"parameters"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        nlohmann::json merged = nlohmann::json::object();
        for (const auto& input : node.inputs) {
            if (!valid_contract(input)) {
                return invalid_contract(node, input.pin_id, "inputs." + input.pin_id);
            }
            auto status = require_allowed_schema(node,
                                                 input,
                                                 "inputs." + input.pin_id + ".schema_id",
                                                 {kSchemaParameters});
            if (!status.ok) return status;

            DataPayload payload;
            status = read_input_payload(context, node, input.pin_id, options, payload);
            if (!status.ok) return status;

            nlohmann::json object;
            status = parse_json_payload(payload, node, input.pin_id, "OO-NODES-PARAM-001", object);
            if (!status.ok) return status;
            if (!object.is_object()) {
                return BuiltinNodeResult::failure("OO-NODES-PARAM-002",
                                                  "parameter merge input must be a JSON object",
                                                  node.node_id,
                                                  input.pin_id,
                                                  "payload",
                                                  "Connect JSON object parameter payloads to ParameterMerge.");
            }
            for (auto it = object.begin(); it != object.end(); ++it) {
                if (merged.contains(it.key()) && !options.allow_parameter_overwrite) {
                    return BuiltinNodeResult::failure("OO-NODES-PARAM-003",
                                                      "parameter merge encountered duplicate key",
                                                      node.node_id,
                                                      input.pin_id,
                                                      it.key(),
                                                      "Rename the key or enable allow_parameter_overwrite explicitly.");
                }
                merged[it.key()] = it.value();
            }
        }

        const compiler::PlanPinContract* output = nullptr;
        auto status = require_output(node, "parameters", output);
        if (!status.ok) return status;
        status = require_allowed_schema(node,
                                        *output,
                                        "outputs.parameters.schema_id",
                                        {kSchemaParameters});
        if (!status.ok) return status;
        return write_output(context, node, "parameters", options, payload_bytes(merged.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

class ParameterMapNode final : public BuiltinNode {
public:
    ParameterMapNode()
        : descriptor_(make_descriptor(kParameterMapId, "Parameter Map", {"input"}, {"output"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* input = nullptr;
        auto status = require_input(node, "input", input);
        if (!status.ok) return status;
        status = require_allowed_schema(node, *input, "inputs.input.schema_id", {kSchemaParameters});
        if (!status.ok) return status;

        const compiler::PlanPinContract* output = nullptr;
        status = require_output(node, "output", output);
        if (!status.ok) return status;
        status = require_allowed_schema(node,
                                        *output,
                                        "outputs.output.schema_id",
                                        {kSchemaParameters, kSchemaUnitValue});
        if (!status.ok) return status;

        DataPayload payload;
        status = read_input_payload(context, node, "input", options, payload);
        if (!status.ok) return status;

        nlohmann::json object;
        status = parse_json_payload(payload, node, "input", "OO-NODES-MAP-001", object);
        if (!status.ok) return status;
        if (!object.is_object()) {
            return BuiltinNodeResult::failure("OO-NODES-MAP-002",
                                              "parameter map input must be a JSON object",
                                              node.node_id,
                                              "input",
                                              "payload",
                                              "Connect a JSON object parameter payload to ParameterMap.");
        }

        const auto mapping_it = options.parameter_maps.find(node.node_id);
        const auto* mapping = mapping_it == options.parameter_maps.end() ? nullptr : &mapping_it->second;
        nlohmann::json mapped = nlohmann::json::object();
        for (auto it = object.begin(); it != object.end(); ++it) {
            std::string target_key = it.key();
            if (mapping != nullptr) {
                const auto mapped_it = mapping->find(it.key());
                if (mapped_it != mapping->end()) target_key = mapped_it->second;
            }
            if (target_key.empty()) {
                return BuiltinNodeResult::failure("OO-NODES-MAP-003",
                                                  "parameter map target key is empty",
                                                  node.node_id,
                                                  "input",
                                                  "parameter_maps",
                                                  "Use non-empty canonical parameter names.");
            }
            if (mapped.contains(target_key)) {
                return BuiltinNodeResult::failure("OO-NODES-MAP-004",
                                                  "parameter map produces duplicate target key",
                                                  node.node_id,
                                                  "input",
                                                  target_key,
                                                  "Adjust the mapping so each source key maps to one unique target key.");
            }
            mapped[std::move(target_key)] = it.value();
        }
        return write_output(context, node, "output", options, payload_bytes(mapped.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

class UnitConvertNode final : public BuiltinNode {
public:
    UnitConvertNode() : descriptor_(make_descriptor(kUnitConvertId, "Unit Convert", {"input"}, {"output"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* input = nullptr;
        auto status = require_input(node, "input", input);
        if (!status.ok) return status;
        status = require_allowed_schema(node, *input, "inputs.input.schema_id", {kSchemaUnitValue});
        if (!status.ok) return status;

        DataPayload payload;
        status = read_input_payload(context, node, "input", options, payload);
        if (!status.ok) return status;

        nlohmann::json object;
        status = parse_json_payload(payload, node, "input", "OO-NODES-UNIT-001", object);
        if (!status.ok) return status;
        if (!object.is_object() || !object.contains("value") || !object.contains("unit")) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-002",
                                              "unit conversion payload must contain value and unit fields",
                                              node.node_id,
                                              "input",
                                              "payload",
                                              "Use {\"value\": number, \"unit\": \"m\"}.");
        }
        if (!object["value"].is_number() || !object["unit"].is_string()) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-003",
                                              "unit conversion value must be numeric and unit must be a string",
                                              node.node_id,
                                              "input",
                                              "payload",
                                              "Use a finite numeric value and a supported unit string.");
        }
        const double value = object["value"].get<double>();
        if (!std::isfinite(value)) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-004",
                                              "unit conversion value is not finite",
                                              node.node_id,
                                              "input",
                                              "payload.value",
                                              "Reject NaN and Infinity before building the graph payload.");
        }
        const auto source_unit_text = object["unit"].get<std::string>();
        const auto source = unit_info(source_unit_text);
        if (!source.has_value()) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-005",
                                              "source unit is not supported",
                                              node.node_id,
                                              "input",
                                              "payload.unit",
                                              "Use m, km, s, ms, Hz, kHz, Pa, uPa, dB, or deg.");
        }
        const auto target_it = options.unit_targets.find(node.node_id);
        if (target_it == options.unit_targets.end() || target_it->second.empty()) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-006",
                                              "target unit is not configured",
                                              node.node_id,
                                              "output",
                                              "unit_targets",
                                              "Set BuiltinRuntimeOptions::unit_targets for this node id.");
        }
        const auto target = unit_info(target_it->second);
        if (!target.has_value()) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-007",
                                              "target unit is not supported",
                                              node.node_id,
                                              "output",
                                              "unit_targets",
                                              "Use m, km, s, ms, Hz, kHz, Pa, uPa, dB, or deg.");
        }
        if (source->dimension != target->dimension) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-008",
                                              "unit dimensions are incompatible",
                                              node.node_id,
                                              "output",
                                              "payload.unit",
                                              "Insert a physically meaningful conversion node instead of changing dimensions.");
        }

        const compiler::PlanPinContract* output = nullptr;
        status = require_output(node, "output", output);
        if (!status.ok) return status;
        status = require_allowed_schema(node, *output, "outputs.output.schema_id", {kSchemaUnitValue});
        if (!status.ok) return status;
        const auto expected_type = type_id_for_unit(target->canonical);
        if (!expected_type.empty() && output->type_id != expected_type) {
            return BuiltinNodeResult::failure("OO-NODES-UNIT-009",
                                              "target unit does not match output PinType",
                                              node.node_id,
                                              "output",
                                              "outputs.output.type_id",
                                              "Set the output pin type to the configured target unit type.");
        }

        object["value"] = (value * source->to_base) / target->to_base;
        object["unit"] = target->canonical;
        return write_output(context, node, "output", options, payload_bytes(object.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

class DataLoadNode final : public BuiltinNode {
public:
    DataLoadNode() : descriptor_(make_descriptor(kDataLoadId, "Data Load", {}, {"data"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* output = nullptr;
        auto status = require_output(node, "data", output);
        if (!status.ok) return status;
        status = require_allowed_schema(node,
                                        *output,
                                        "outputs.data.schema_id",
                                        {kSchemaData, kSchemaParameters, kSchemaUnitValue});
        if (!status.ok) return status;

        const auto path_it = options.load_paths.find(node.node_id);
        if (path_it == options.load_paths.end()) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-001",
                                              "load path is not configured",
                                              node.node_id,
                                              "data",
                                              "load_paths",
                                              "Set BuiltinRuntimeOptions::load_paths for this node id.");
        }
        status = validate_path(node, path_it->second, "OO-NODES-LOAD-002", "load_paths", options);
        if (!status.ok) return status;

        std::error_code ec;
        if (!std::filesystem::exists(path_it->second, ec) || ec) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-003",
                                              "load path does not exist",
                                              node.node_id,
                                              "data",
                                              "load_paths",
                                              "Point DataLoad at an existing regular file.");
        }
        if (!std::filesystem::is_regular_file(path_it->second, ec) || ec) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-004",
                                              "load path is not a regular file",
                                              node.node_id,
                                              "data",
                                              "load_paths",
                                              "Use a regular JSON payload file.");
        }
        const auto file_size = std::filesystem::file_size(path_it->second, ec);
        if (ec || file_size > options.max_payload_bytes) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-005",
                                              "load file exceeds builtin payload limit",
                                              node.node_id,
                                              "data",
                                              "load_paths",
                                              "Reduce file size or raise BuiltinRuntimeOptions::max_payload_bytes.");
        }

        std::ifstream input(path_it->second, std::ios::binary);
        if (!input) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-006",
                                              "load file cannot be opened",
                                              node.node_id,
                                              "data",
                                              "load_paths",
                                              "Check file permissions before executing the graph.");
        }
        DataPayload payload(static_cast<std::size_t>(file_size));
        if (!payload.empty()) {
            input.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
        }
        if (!input.good() && !input.eof()) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-007",
                                              "load file cannot be read",
                                              node.node_id,
                                              "data",
                                              "load_paths",
                                              "Retry after fixing filesystem read errors.");
        }

        nlohmann::json parsed;
        status = parse_json_payload(payload, node, "data", "OO-NODES-LOAD-008", parsed);
        if (!status.ok) return status;
        if (!parsed.is_object() && !parsed.is_array()) {
            return BuiltinNodeResult::failure("OO-NODES-LOAD-009",
                                              "load payload must be a JSON object or array",
                                              node.node_id,
                                              "data",
                                              "payload",
                                              "Wrap scalar values in an object with named fields.");
        }
        return write_output(context, node, "data", options, std::move(payload));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

class DataSaveNode final : public BuiltinNode {
public:
    DataSaveNode() : descriptor_(make_descriptor(kDataSaveId, "Data Save", {"data"}, {})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* input = nullptr;
        auto status = require_input(node, "data", input);
        if (!status.ok) return status;
        status = require_allowed_schema(node,
                                        *input,
                                        "inputs.data.schema_id",
                                        {kSchemaData, kSchemaParameters, kSchemaUnitValue});
        if (!status.ok) return status;

        DataPayload payload;
        status = read_input_payload(context, node, "data", options, payload);
        if (!status.ok) return status;

        const auto path_it = options.save_paths.find(node.node_id);
        if (path_it == options.save_paths.end()) {
            return BuiltinNodeResult::failure("OO-NODES-SAVE-001",
                                              "save path is not configured",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Set BuiltinRuntimeOptions::save_paths for this node id.");
        }
        status = validate_path(node, path_it->second, "OO-NODES-SAVE-002", "save_paths", options);
        if (!status.ok) return status;

        std::error_code ec;
        const auto parent = path_it->second.parent_path();
        if (!parent.empty() && (!std::filesystem::exists(parent, ec) || ec)) {
            return BuiltinNodeResult::failure("OO-NODES-SAVE-003",
                                              "save parent directory does not exist",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Create the parent directory before executing the graph.");
        }
        if (std::filesystem::exists(path_it->second, ec) && !options.allow_output_overwrite) {
            return BuiltinNodeResult::failure("OO-NODES-SAVE-004",
                                              "save path already exists and overwrite is disabled",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Choose a new output path or enable allow_output_overwrite explicitly.");
        }
        if (std::filesystem::is_directory(path_it->second, ec)) {
            return BuiltinNodeResult::failure("OO-NODES-SAVE-005",
                                              "save path points to a directory",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Choose a file path for DataSave output.");
        }

        std::ofstream output(path_it->second, std::ios::binary | std::ios::trunc);
        if (!output) {
            return BuiltinNodeResult::failure("OO-NODES-SAVE-006",
                                              "save file cannot be opened",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Check file permissions before executing the graph.");
        }
        if (!payload.empty()) {
            output.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
        }
        if (!output.good()) {
            return BuiltinNodeResult::failure("OO-NODES-SAVE-007",
                                              "save file cannot be written",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Retry after fixing filesystem write errors.");
        }
        return BuiltinNodeResult::success();
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

[[nodiscard]] BuiltinNodeResult write_file_payload(const compiler::PlanNode& node,
                                                   std::string_view pin_id,
                                                   const std::filesystem::path& path,
                                                   const DataPayload& payload,
                                                   const BuiltinRuntimeOptions& options) {
    auto status = validate_path(node, path, "OO-NODES-SINK-001", "save_paths", options);
    if (!status.ok) return status;

    std::error_code ec;
    const auto parent = path.parent_path();
    if (!parent.empty() && (!std::filesystem::exists(parent, ec) || ec)) {
        return BuiltinNodeResult::failure("OO-NODES-SINK-002",
                                          "sink parent directory does not exist",
                                          node.node_id,
                                          std::string(pin_id),
                                          "save_paths",
                                          "Create the parent directory before executing the sink node.");
    }
    if (std::filesystem::exists(path, ec) && !options.allow_output_overwrite) {
        return BuiltinNodeResult::failure("OO-NODES-SINK-003",
                                          "sink output path already exists and overwrite is disabled",
                                          node.node_id,
                                          std::string(pin_id),
                                          "save_paths",
                                          "Choose a new output path or enable overwrite for this run.");
    }
    if (std::filesystem::is_directory(path, ec)) {
        return BuiltinNodeResult::failure("OO-NODES-SINK-004",
                                          "sink output path points to a directory",
                                          node.node_id,
                                          std::string(pin_id),
                                          "save_paths",
                                          "Choose a file path for sink output.");
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return BuiltinNodeResult::failure("OO-NODES-SINK-005",
                                          "sink output file cannot be opened",
                                          node.node_id,
                                          std::string(pin_id),
                                          "save_paths",
                                          "Check file permissions before executing the graph.");
    }
    if (!payload.empty()) {
        output.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }
    if (!output.good()) {
        return BuiltinNodeResult::failure("OO-NODES-SINK-006",
                                          "sink output file cannot be written",
                                          node.node_id,
                                          std::string(pin_id),
                                          "save_paths",
                                          "Retry after fixing filesystem write errors.");
    }
    return BuiltinNodeResult::success();
}

class SaveJsonSinkNode final : public BuiltinNode {
public:
    SaveJsonSinkNode() : descriptor_(make_descriptor(kSinkSaveJsonId, "Save JSON", {"data"}, {"summary"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* input = nullptr;
        auto status = require_input(node, "data", input);
        if (!status.ok) return status;
        DataPayload payload;
        status = read_input_payload(context, node, "data", options, payload);
        if (!status.ok) return status;
        nlohmann::json parsed;
        status = parse_json_payload(payload, node, "data", "OO-NODES-SINK-JSON-001", parsed);
        if (!status.ok) return status;

        const auto path_it = options.save_paths.find(node.node_id);
        if (path_it == options.save_paths.end()) {
            return BuiltinNodeResult::failure("OO-NODES-SINK-JSON-002",
                                              "SaveJson path is not configured",
                                              node.node_id,
                                              "data",
                                              "save_paths",
                                              "Configure a save path for this sink node.");
        }
        status = write_file_payload(node, "data", path_it->second, payload, options);
        if (!status.ok) return status;

        nlohmann::json summary = {
            {"kind", "save_json"},
            {"path", path_it->second.generic_string()},
            {"bytes", payload.size()},
            {"input_schema", input->schema_id},
        };
        return write_output(context, node, "summary", options, payload_bytes(summary.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

class SaveArtifactSinkNode final : public BuiltinNode {
public:
    SaveArtifactSinkNode()
        : descriptor_(make_descriptor(kSinkSaveArtifactId, "Save Artifact", {"artifact"}, {"summary"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* input = nullptr;
        auto status = require_input(node, "artifact", input);
        if (!status.ok) return status;
        DataPayload payload;
        status = read_input_payload(context, node, "artifact", options, payload);
        if (!status.ok) return status;

        nlohmann::json parsed = nlohmann::json::parse(payload_text(payload), nullptr, false);
        nlohmann::json summary = {
            {"kind", "save_artifact"},
            {"bytes", payload.size()},
            {"input_schema", input->schema_id},
            {"artifact_descriptor", parsed.is_object() && parsed.contains("artifact")},
        };
        const auto path_it = options.save_paths.find(node.node_id);
        if (path_it != options.save_paths.end()) {
            status = write_file_payload(node, "artifact", path_it->second, payload, options);
            if (!status.ok) return status;
            summary["path"] = path_it->second.generic_string();
        }
        return write_output(context, node, "summary", options, payload_bytes(summary.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

class PlotPreviewSinkNode final : public BuiltinNode {
public:
    PlotPreviewSinkNode()
        : descriptor_(make_descriptor(kSinkPlotPreviewId, "Plot Preview", {"data"}, {"summary"})) {}

    [[nodiscard]] const BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] BuiltinNodeResult execute(const compiler::PlanNode& node,
                                            runtime::RunContext& context,
                                            const BuiltinRuntimeOptions& options) const override {
        const compiler::PlanPinContract* input = nullptr;
        auto status = require_input(node, "data", input);
        if (!status.ok) return status;
        DataPayload payload;
        status = read_input_payload(context, node, "data", options, payload);
        if (!status.ok) return status;
        auto parsed = nlohmann::json::parse(payload_text(payload), nullptr, false);
        nlohmann::json summary = {
            {"kind", "plot_preview"},
            {"bytes", payload.size()},
            {"input_schema", input->schema_id},
            {"json_type", parsed.is_discarded() ? "binary" : parsed.type_name()},
        };
        if (parsed.is_object()) {
            summary["field_count"] = parsed.size();
        } else if (parsed.is_array()) {
            summary["item_count"] = parsed.size();
        }
        return write_output(context, node, "summary", options, payload_bytes(summary.dump()));
    }

private:
    BuiltinNodeDescriptor descriptor_;
};

}  // namespace

BuiltinNodeResult BuiltinNodeResult::success() noexcept {
    return {};
}

BuiltinNodeResult BuiltinNodeResult::failure(std::string code,
                                             std::string message,
                                             std::string node_id,
                                             std::string pin_id,
                                             std::string field_path,
                                             std::string suggestion) {
    BuiltinNodeResult result;
    result.ok = false;
    result.diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    result.diagnostic.node_id = std::move(node_id);
    result.diagnostic.pin_id = std::move(pin_id);
    result.diagnostic.field_path = std::move(field_path);
    result.diagnostic.suggestion = std::move(suggestion);
    return result;
}

Status BuiltinNodeRegistry::register_node(std::shared_ptr<const BuiltinNode> node) {
    if (!node) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "builtin node pointer is null",
                             "nodes",
                             {},
                             {},
                             "node",
                             "Register a valid BuiltinNode instance.");
    }
    const auto& id = node->descriptor().manifest_node_id;
    if (id.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "builtin node manifest id is empty",
                             "nodes",
                             {},
                             {},
                             "manifest_node_id",
                             "Use a stable manifest node id.");
    }
    if (nodes_.find(id) != nodes_.end()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "duplicate builtin node manifest id: " + id,
                             "nodes",
                             {},
                             {},
                             "manifest_node_id",
                             "Register each builtin manifest id once.");
    }
    nodes_.emplace(id, std::move(node));
    return Status::Ok();
}

const BuiltinNode* BuiltinNodeRegistry::find_node(std::string_view manifest_node_id) const noexcept {
    const auto it = nodes_.find(std::string(manifest_node_id));
    return it == nodes_.end() ? nullptr : it->second.get();
}

std::vector<BuiltinNodeDescriptor> BuiltinNodeRegistry::descriptors() const {
    std::vector<BuiltinNodeDescriptor> result;
    result.reserve(nodes_.size());
    for (const auto& entry : nodes_) result.push_back(entry.second->descriptor());
    std::sort(result.begin(), result.end(), [](const BuiltinNodeDescriptor& lhs,
                                               const BuiltinNodeDescriptor& rhs) {
        return lhs.manifest_node_id < rhs.manifest_node_id;
    });
    return result;
}

Status BuiltinNodeRegistry::install_into(runtime::NodeExecutorRegistry& registry,
                                         BuiltinRuntimeOptions options) const {
    for (const auto& entry : nodes_) {
        auto node = entry.second;
        auto installed = registry.register_executor(
            entry.first,
            [node = std::move(node), options](const compiler::PlanNode& plan_node,
                                              runtime::RunContext& context) {
                auto result = node->execute(plan_node, context, options);
                if (!result.ok) {
                    const auto message = result.diagnostic.message;
                    auto diagnostic = std::move(result.diagnostic);
                    diagnostic.run_id = context.run_id();
                    if (diagnostic.node_id.empty()) diagnostic.node_id = plan_node.node_id;
                    context.diagnostic_sink().emit(std::move(diagnostic));
                    throw std::runtime_error(message);
                }
            });
        if (!installed) {
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "failed to install builtin node executor: " + entry.first,
                                 "nodes",
                                 {},
                                 {},
                                 "manifest_node_id",
                                 "Ensure the runtime executor registry has no duplicate manifest id.");
        }
    }
    return Status::Ok();
}

BuiltinNodeRegistry make_default_builtin_node_registry() {
    BuiltinNodeRegistry registry;
    auto add = [&](std::shared_ptr<const BuiltinNode> node) {
        const auto status = registry.register_node(std::move(node));
        if (status.is_error()) throw std::logic_error(status.message());
    };
    add(std::make_shared<ConstantNode>());
    add(std::make_shared<ParameterMergeNode>());
    add(std::make_shared<ParameterMapNode>());
    add(std::make_shared<UnitConvertNode>());
    add(std::make_shared<DataLoadNode>());
    add(std::make_shared<DataSaveNode>());
    add(std::make_shared<ValueControlNode>(kValueNumberId, "Number", ValueControlKind::kNumber));
    add(std::make_shared<ValueControlNode>(kValueStringId, "String", ValueControlKind::kString));
    add(std::make_shared<ValueControlNode>(kValueBoolId, "Bool", ValueControlKind::kBool));
    add(std::make_shared<ValueControlNode>(kValueEnumId, "Enum", ValueControlKind::kEnum));
    add(std::make_shared<ValueControlNode>(kValueJsonId, "JSON", ValueControlKind::kJson));
    add(std::make_shared<ValueControlNode>(kValueArrayId, "Array", ValueControlKind::kArray));
    add(std::make_shared<ValueControlNode>(kValueFilePathId, "File Path", ValueControlKind::kFilePath));
    add(std::make_shared<SaveJsonSinkNode>());
    add(std::make_shared<SaveArtifactSinkNode>());
    add(std::make_shared<PlotPreviewSinkNode>());
    return registry;
}

Status install_builtin_node_executors(runtime::NodeExecutorRegistry& registry,
                                      BuiltinRuntimeOptions options) {
    return make_default_builtin_node_registry().install_into(registry, std::move(options));
}

plugin::PluginManifest builtin_plugin_manifest() {
    plugin::PluginManifest manifest;
    manifest.plugin_id = kPluginId;
    manifest.name = "OpenOcean Builtin Nodes";
    manifest.version = "0.7.0";
    manifest.abi_version = "m07";
    manifest.runtime_requirements = {plugin::RuntimeRequirement{"openocean.runtime", ">=0.6"}};
    manifest.nodes = {
        node_manifest(kConstantId,
                      "Constant",
                      core::DomainRole::kDataSource,
                      {},
                      {kSchemaValue, kSchemaParameters, kSchemaData, kSchemaUnitValue}),
        node_manifest(kParameterMergeId,
                      "Parameter Merge",
                      core::DomainRole::kControl,
                      {kSchemaParameters},
                      {kSchemaParameters}),
        node_manifest(kParameterMapId,
                      "Parameter Map",
                      core::DomainRole::kControl,
                      {kSchemaParameters},
                      {kSchemaParameters, kSchemaUnitValue}),
        node_manifest(kUnitConvertId,
                      "Unit Convert",
                      core::DomainRole::kControl,
                      {kSchemaUnitValue},
                      {kSchemaUnitValue}),
        node_manifest(kDataLoadId,
                      "Data Load",
                      core::DomainRole::kDataSource,
                      {},
                      {kSchemaData, kSchemaParameters, kSchemaUnitValue},
                      {plugin::InputMode::kOfflineFile}),
        node_manifest(kDataSaveId,
                      "Data Save",
                      core::DomainRole::kControl,
                      {kSchemaData, kSchemaParameters, kSchemaUnitValue},
                      {}),
        node_manifest(kValueNumberId, "Number", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kValueStringId, "String", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kValueBoolId, "Bool", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kValueEnumId, "Enum", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kValueJsonId, "JSON", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kValueArrayId, "Array", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kValueFilePathId, "File Path", core::DomainRole::kDataSource, {}, {kSchemaValue}),
        node_manifest(kSinkSaveJsonId,
                      "Save JSON",
                      core::DomainRole::kControl,
                      {kSchemaValue, kSchemaData, kSchemaParameters, kSchemaUnitValue},
                      {kSchemaSinkSummary}),
        node_manifest(kSinkSaveArtifactId,
                      "Save Artifact",
                      core::DomainRole::kControl,
                      {kSchemaValue, kSchemaData, kSchemaParameters, kSchemaUnitValue},
                      {kSchemaSinkSummary}),
        node_manifest(kSinkPlotPreviewId,
                      "Plot Preview",
                      core::DomainRole::kControl,
                      {kSchemaValue, kSchemaData, kSchemaParameters, kSchemaUnitValue},
                      {kSchemaSinkSummary}),
    };
    return manifest;
}

std::vector<schema::Schema> builtin_schemas() {
    schema::Schema value;
    value.name = kSchemaValue;
    value.version = 1;
    value.description = "Generic builtin JSON value payload.";
    value.fields = {field("value", schema::FieldType::kObject, false)};

    schema::Schema parameters;
    parameters.name = kSchemaParameters;
    parameters.version = 1;
    parameters.description = "Canonical builtin parameter object payload.";
    parameters.fields = {field("parameters", schema::FieldType::kObject, false)};

    schema::Schema data;
    data.name = kSchemaData;
    data.version = 1;
    data.description = "Generic builtin JSON data payload.";
    data.fields = {field("payload", schema::FieldType::kObject, false)};

    schema::Schema unit_value;
    unit_value.name = kSchemaUnitValue;
    unit_value.version = 1;
    unit_value.description = "Finite numeric value with an explicit engineering unit.";
    unit_value.fields = {
        field("value", schema::FieldType::kFloat64, true),
        field("unit", schema::FieldType::kString, true),
    };

    schema::Schema sink_summary;
    sink_summary.name = kSchemaSinkSummary;
    sink_summary.version = 1;
    sink_summary.description = "Summary emitted by builtin sink and preview nodes.";
    sink_summary.fields = {
        field("kind", schema::FieldType::kString, true),
        field("path", schema::FieldType::kString, false),
        field("bytes", schema::FieldType::kInt64, false),
        field("input_schema", schema::FieldType::kString, false),
    };

    return {value, parameters, data, unit_value, sink_summary};
}

std::vector<types::PinType> builtin_pin_types() {
    return {
        pin_type(kTypeValue, kSchemaValue),
        pin_type(kTypeParameters, kSchemaParameters),
        pin_type(kTypeData, kSchemaData),
        pin_type(kTypeSinkSummary, kSchemaSinkSummary),
        pin_type(kTypeUnitM, kSchemaUnitValue, "m"),
        pin_type(kTypeUnitKm, kSchemaUnitValue, "km"),
        pin_type(kTypeUnitS, kSchemaUnitValue, "s"),
        pin_type(kTypeUnitMs, kSchemaUnitValue, "ms"),
        pin_type(kTypeUnitHz, kSchemaUnitValue, "Hz"),
        pin_type(kTypeUnitKHz, kSchemaUnitValue, "kHz"),
        pin_type(kTypeUnitPa, kSchemaUnitValue, "Pa"),
        pin_type(kTypeUnitUPa, kSchemaUnitValue, "uPa"),
        pin_type(kTypeUnitDb, kSchemaUnitValue, "dB"),
        pin_type(kTypeUnitDeg, kSchemaUnitValue, "deg"),
    };
}

types::TypeRegistry builtin_type_registry() {
    types::TypeRegistry registry;
    for (auto type : builtin_pin_types()) {
        const auto result = registry.register_type(std::move(type));
        if (!result.ok()) throw std::logic_error("builtin PinType registration failed");
    }
    return registry;
}

}  // namespace openocean::nodes
