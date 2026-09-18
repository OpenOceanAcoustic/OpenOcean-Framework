#include <algorithm>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "openocean/blueprint/serializer.hpp"
#include "openocean/io/json.hpp"

namespace openocean {
namespace blueprint {

std::string_view to_string(GraphExecutionModel model) noexcept {
    switch (model) {
        case GraphExecutionModel::kDataflow:
            return "dataflow";
        case GraphExecutionModel::kHybridToken:
            return "hybrid_token";
    }
    return "dataflow";
}

GraphExecutionModel graph_execution_model_from_string(std::string_view text) noexcept {
    return text == "hybrid_token" ? GraphExecutionModel::kHybridToken
                                  : GraphExecutionModel::kDataflow;
}

std::string_view to_string(UnhandledFailurePolicy policy) noexcept {
    switch (policy) {
        case UnhandledFailurePolicy::kGraphFailed:
            return "graph_failed";
    }
    return "graph_failed";
}

UnhandledFailurePolicy unhandled_failure_policy_from_string(std::string_view) noexcept {
    return UnhandledFailurePolicy::kGraphFailed;
}

std::string_view to_string(NodeActivationMode mode) noexcept {
    switch (mode) {
        case NodeActivationMode::kExecAction:
            return "exec_action";
        case NodeActivationMode::kPureData:
            return "pure_data";
    }
    return "exec_action";
}

NodeActivationMode node_activation_mode_from_string(std::string_view text) noexcept {
    return text == "pure_data" ? NodeActivationMode::kPureData : NodeActivationMode::kExecAction;
}

namespace {
void require_enum(const nlohmann::json& j, const char* field,
                  std::initializer_list<std::string_view> values) {
    if (!j.contains(field)) return;
    const auto value = j.at(field).get<std::string>();
    if (std::find(values.begin(), values.end(), value) == values.end())
        throw std::invalid_argument(std::string("unknown graph enum: ") + field + "=" + value);
}
void require_arrays(const nlohmann::json& j, std::initializer_list<const char*> fields) {
    for (const auto* field : fields)
        if (j.contains(field) && !j.at(field).is_array())
            throw std::invalid_argument(std::string("graph field must be an array: ") + field);
}

template <typename T>
bool contains_id(const std::vector<T>& items, std::string_view id) {
    return std::any_of(items.begin(), items.end(), [&](const T& item) { return item.id == id; });
}

std::vector<std::string> string_array(const nlohmann::json& j) {
    return j.get<std::vector<std::string>>();
}

bool has_duplicate_pin_ids(const Node& node) {
    std::unordered_set<std::string> seen;
    for (const auto& pin : node.inputs) {
        if (!seen.insert(pin.id).second) return true;
    }
    for (const auto& pin : node.outputs) {
        if (!seen.insert(pin.id).second) return true;
    }
    return false;
}

void validate_pins(const Node& node, std::size_t node_index, GraphValidationResult& result) {
    for (std::size_t i = 0; i < node.inputs.size(); ++i) {
        const auto& pin = node.inputs[i];
        const auto field_path =
            "nodes[" + std::to_string(node_index) + "].inputs[" + std::to_string(i) + "]";
        if (pin.id.empty()) {
            result.add_error("OO-BLUEPRINT-PIN-001", "pin id is required", node.id, {}, field_path,
                             "Provide a stable pin id so diagnostics can highlight this pin.");
        }
        if (pin.direction != PinDirection::kInput) {
            result.add_error("OO-BLUEPRINT-PIN-002", "input pin must have input direction", node.id,
                             pin.id, field_path + "." + pin.id,
                             "Move this pin to outputs or set direction to input.");
        }
    }
    for (std::size_t i = 0; i < node.outputs.size(); ++i) {
        const auto& pin = node.outputs[i];
        const auto field_path =
            "nodes[" + std::to_string(node_index) + "].outputs[" + std::to_string(i) + "]";
        if (pin.id.empty()) {
            result.add_error("OO-BLUEPRINT-PIN-001", "pin id is required", node.id, {}, field_path,
                             "Provide a stable pin id so diagnostics can highlight this pin.");
        }
        if (pin.direction != PinDirection::kOutput) {
            result.add_error("OO-BLUEPRINT-PIN-003", "output pin must have output direction",
                             node.id, pin.id, field_path + "." + pin.id,
                             "Move this pin to inputs or set direction to output.");
        }
    }
    if (has_duplicate_pin_ids(node)) {
        result.add_error("OO-BLUEPRINT-PIN-004", "duplicate pin id inside node", node.id, {},
                         "nodes." + node.id + ".pins", "Pin ids must be unique inside a node.");
    }
}

}  // namespace

std::string_view to_string(PinDirection direction) noexcept {
    switch (direction) {
        case PinDirection::kInput:
            return "input";
        case PinDirection::kOutput:
            return "output";
    }
    return "input";
}

PinDirection pin_direction_from_string(std::string_view text) noexcept {
    if (text == "output") return PinDirection::kOutput;
    return PinDirection::kInput;
}

std::string_view to_string(PinKind kind) noexcept {
    switch (kind) {
        case PinKind::kData:
            return "data";
        case PinKind::kExec:
            return "exec";
        case PinKind::kEvent:
            return "event";
    }
    return "data";
}

PinKind pin_kind_from_string(std::string_view text) noexcept {
    if (text == "exec") return PinKind::kExec;
    if (text == "event") return PinKind::kEvent;
    return PinKind::kData;
}

std::string_view to_string(ExecOutcomeClass value) noexcept {
    switch (value) {
        case ExecOutcomeClass::kNone:
            return "none";
        case ExecOutcomeClass::kSuccess:
            return "success";
        case ExecOutcomeClass::kControl:
            return "control";
        case ExecOutcomeClass::kFailure:
            return "failure";
        case ExecOutcomeClass::kCancellation:
            return "cancellation";
    }
    return "none";
}

ExecOutcomeClass exec_outcome_class_from_string(std::string_view text) noexcept {
    if (text == "success") return ExecOutcomeClass::kSuccess;
    if (text == "control") return ExecOutcomeClass::kControl;
    if (text == "failure") return ExecOutcomeClass::kFailure;
    if (text == "cancellation") return ExecOutcomeClass::kCancellation;
    return ExecOutcomeClass::kNone;
}

std::string_view to_string(EdgeKind kind) noexcept {
    switch (kind) {
        case EdgeKind::kData:
            return "data";
        case EdgeKind::kExec:
            return "exec";
        case EdgeKind::kEvent:
            return "event";
    }
    return "data";
}

std::string_view to_string(ControlNodeKind kind) noexcept {
    switch (kind) {
        case ControlNodeKind::kNone:
            return "none";
        case ControlNodeKind::kEntry:
            return "entry";
        case ControlNodeKind::kIf:
            return "if";
        case ControlNodeKind::kSequence:
            return "sequence";
        case ControlNodeKind::kForEach:
            return "foreach";
        case ControlNodeKind::kWhile:
            return "while";
        case ControlNodeKind::kContinue:
            return "continue";
        case ControlNodeKind::kBreak:
            return "break";
        case ControlNodeKind::kPhi:
            return "phi";
        case ControlNodeKind::kReturn:
            return "return";
        case ControlNodeKind::kParallelFork:
            return "parallel_fork";
        case ControlNodeKind::kParallelJoin:
            return "parallel_join";
        case ControlNodeKind::kSubWorkflow:
            return "subworkflow";
        case ControlNodeKind::kOptimizer:
            return "optimizer";
        case ControlNodeKind::kUnknown:
            return "unknown";
    }
    return "unknown";
}

ControlNodeKind control_node_kind_from_string(std::string_view text) noexcept {
    if (text == "none" || text.empty()) return ControlNodeKind::kNone;
    if (text == "entry") return ControlNodeKind::kEntry;
    if (text == "if" || text == "branch") return ControlNodeKind::kIf;
    if (text == "sequence") return ControlNodeKind::kSequence;
    if (text == "foreach" || text == "for_each" || text == "for-each") {
        return ControlNodeKind::kForEach;
    }
    if (text == "while") return ControlNodeKind::kWhile;
    if (text == "continue") return ControlNodeKind::kContinue;
    if (text == "break") return ControlNodeKind::kBreak;
    if (text == "phi") return ControlNodeKind::kPhi;
    if (text == "return") return ControlNodeKind::kReturn;
    if (text == "parallel_fork") return ControlNodeKind::kParallelFork;
    if (text == "parallel_join") return ControlNodeKind::kParallelJoin;
    if (text == "subworkflow" || text == "sub_workflow") return ControlNodeKind::kSubWorkflow;
    if (text == "optimizer") return ControlNodeKind::kOptimizer;
    return ControlNodeKind::kUnknown;
}

EdgeKind edge_kind_from_string(std::string_view text) noexcept {
    if (text == "exec") return EdgeKind::kExec;
    if (text == "event") return EdgeKind::kEvent;
    return EdgeKind::kData;
}

bool Pin::operator==(const Pin& rhs) const noexcept {
    return id == rhs.id && display_name == rhs.display_name && direction == rhs.direction &&
           kind == rhs.kind && schema_id == rhs.schema_id &&
           contract_version == rhs.contract_version && type_id == rhs.type_id &&
           adapter_id == rhs.adapter_id && dataset_mapping_id == rhs.dataset_mapping_id &&
           exec == rhs.exec;
}

void to_json(nlohmann::json& j, const ExecPinSemantics& semantics) {
    j = nlohmann::json{
        {"outcome_id", semantics.outcome_id},
        {"outcome_class", std::string(to_string(semantics.outcome_class))},
        {"terminal_allowed", semantics.terminal_allowed},
    };
}

void from_json(const nlohmann::json& j, ExecPinSemantics& semantics) {
    require_enum(j, "outcome_class", {"none", "success", "control", "failure", "cancellation"});
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    semantics.outcome_id = j.value("outcome_id", "");
    semantics.outcome_class = exec_outcome_class_from_string(j.value("outcome_class", "none"));
    semantics.terminal_allowed = j.value("terminal_allowed", false);
}

void to_json(nlohmann::json& j, const Pin& pin) {
    j = nlohmann::json{
        {"id", pin.id},
        {"display_name", pin.display_name},
        {"direction", std::string(to_string(pin.direction))},
        {"kind", std::string(to_string(pin.kind))},
        {"schema_id", pin.schema_id},
        {"contract_version", pin.contract_version},
        {"type_id", pin.type_id},
    };
    if (!pin.adapter_id.empty()) j["adapter_id"] = pin.adapter_id;
    if (!pin.dataset_mapping_id.empty()) j["dataset_mapping_id"] = pin.dataset_mapping_id;
    if (!pin.exec.empty()) j["exec"] = pin.exec;
}

void from_json(const nlohmann::json& j, Pin& pin) {
    require_enum(j, "kind", {"data", "exec", "event"});
    require_enum(j, "direction", {"input", "output"});
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    pin.id = j.value("id", "");
    pin.display_name = j.value("display_name", "");
    pin.direction = pin_direction_from_string(j.value("direction", "input"));
    pin.kind = pin_kind_from_string(j.value("kind", "data"));
    pin.schema_id = j.value("schema_id", "");
    pin.contract_version = j.value("contract_version", 1U);
    pin.type_id = j.value("type_id", "");
    pin.adapter_id = j.value("adapter_id", "");
    pin.dataset_mapping_id = j.value("dataset_mapping_id", "");
    pin.exec = ExecPinSemantics{};
    if (auto it = j.find("exec"); it != j.end()) from_json(*it, pin.exec);
}

bool NodeMetadata::operator==(const NodeMetadata& rhs) const noexcept {
    return position_x == rhs.position_x && position_y == rhs.position_y && comment == rhs.comment &&
           ui == rhs.ui;
}

bool ControlSpec::empty() const noexcept {
    return kind == ControlNodeKind::kNone && version == 1 && max_iterations == 0 &&
           max_elapsed_ms == 0 && subworkflow_id.empty() && parameter_pin_id.empty() &&
           condition_pin_id.empty() && body_entry_pin_id.empty() && attributes.empty();
}

bool ControlSpec::operator==(const ControlSpec& rhs) const noexcept {
    return kind == rhs.kind && version == rhs.version && max_iterations == rhs.max_iterations &&
           max_elapsed_ms == rhs.max_elapsed_ms && subworkflow_id == rhs.subworkflow_id &&
           parameter_pin_id == rhs.parameter_pin_id && condition_pin_id == rhs.condition_pin_id &&
           body_entry_pin_id == rhs.body_entry_pin_id && attributes == rhs.attributes;
}

const Pin* Node::find_pin(std::string_view pin_id) const noexcept {
    auto input_it = std::find_if(inputs.begin(), inputs.end(),
                                 [&](const Pin& pin) { return pin.id == pin_id; });
    if (input_it != inputs.end()) return &(*input_it);

    auto output_it = std::find_if(outputs.begin(), outputs.end(),
                                  [&](const Pin& pin) { return pin.id == pin_id; });
    return output_it == outputs.end() ? nullptr : &(*output_it);
}

Pin* Node::find_pin(std::string_view pin_id) noexcept {
    return const_cast<Pin*>(std::as_const(*this).find_pin(pin_id));
}

bool Node::operator==(const Node& rhs) const noexcept {
    return id == rhs.id && manifest_node_id == rhs.manifest_node_id &&
           display_name == rhs.display_name && plugin_id == rhs.plugin_id &&
           plugin_version == rhs.plugin_version && abi_version == rhs.abi_version &&
           contract_version == rhs.contract_version && adapter_id == rhs.adapter_id &&
           adapter_version == rhs.adapter_version && dataset_mapping_id == rhs.dataset_mapping_id &&
           input_mode == rhs.input_mode && streaming_mode == rhs.streaming_mode &&
           inputs == rhs.inputs && outputs == rhs.outputs && metadata == rhs.metadata &&
           control == rhs.control && language == rhs.language && execution == rhs.execution &&
           activation_mode == rhs.activation_mode;
}

void to_json(nlohmann::json& j, const NodeMetadata& metadata) {
    j = nlohmann::json{
        {"position_x", metadata.position_x},
        {"position_y", metadata.position_y},
        {"comment", metadata.comment},
        {"ui", metadata.ui},
    };
}

void from_json(const nlohmann::json& j, NodeMetadata& metadata) {
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    metadata.position_x = j.value("position_x", 0.0);
    metadata.position_y = j.value("position_y", 0.0);
    metadata.comment = j.value("comment", "");
    metadata.ui.clear();
    if (auto it = j.find("ui"); it != j.end() && it->is_object()) {
        metadata.ui = it->get<std::map<std::string, std::string>>();
    }
}

void to_json(nlohmann::json& j, const ControlSpec& control) {
    j = nlohmann::json{
        {"kind", std::string(to_string(control.kind))},
        {"version", control.version},
    };
    if (control.max_iterations > 0) j["max_iterations"] = control.max_iterations;
    if (control.max_elapsed_ms > 0) j["max_elapsed_ms"] = control.max_elapsed_ms;
    if (!control.subworkflow_id.empty()) j["subworkflow_id"] = control.subworkflow_id;
    if (!control.parameter_pin_id.empty()) j["parameter_pin_id"] = control.parameter_pin_id;
    if (!control.condition_pin_id.empty()) j["condition_pin_id"] = control.condition_pin_id;
    if (!control.body_entry_pin_id.empty()) j["body_entry_pin_id"] = control.body_entry_pin_id;
    if (!control.attributes.empty()) j["attributes"] = control.attributes;
}

void from_json(const nlohmann::json& j, ControlSpec& control) {
    control = ControlSpec{};
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    control.kind = control_node_kind_from_string(j.value("kind", "none"));
    control.version = j.value("version", 1U);
    control.max_iterations = j.value("max_iterations", std::uint64_t{0});
    control.max_elapsed_ms = j.value("max_elapsed_ms", std::uint64_t{0});
    control.subworkflow_id = j.value("subworkflow_id", "");
    control.parameter_pin_id = j.value("parameter_pin_id", "");
    control.condition_pin_id = j.value("condition_pin_id", "");
    control.body_entry_pin_id = j.value("body_entry_pin_id", "");
    if (auto it = j.find("attributes"); it != j.end() && it->is_object()) {
        control.attributes = it->get<std::map<std::string, std::string>>();
    }
}

void to_json(nlohmann::json& j, const Node& node) {
    j = nlohmann::json{
        {"id", node.id},
        {"manifest_node_id", node.manifest_node_id},
        {"display_name", node.display_name},
        {"plugin_id", node.plugin_id},
        {"contract_version", node.contract_version},
        {"inputs", node.inputs},
        {"outputs", node.outputs},
        {"metadata", node.metadata},
        {"activation_mode", std::string(to_string(node.activation_mode))},
    };
    if (!node.plugin_version.empty()) j["plugin_version"] = node.plugin_version;
    if (!node.abi_version.empty()) j["abi_version"] = node.abi_version;
    if (!node.adapter_id.empty()) j["adapter_id"] = node.adapter_id;
    if (!node.adapter_version.empty()) j["adapter_version"] = node.adapter_version;
    if (!node.dataset_mapping_id.empty()) j["dataset_mapping_id"] = node.dataset_mapping_id;
    if (!node.input_mode.empty()) j["input_mode"] = node.input_mode;
    if (!node.streaming_mode.empty()) j["streaming_mode"] = node.streaming_mode;
    if (!node.control.empty()) j["control"] = node.control;
    if (!node.language.empty()) j["language"] = node.language;
    if (node.execution.mode != simulation::NodeExecutionMode::kBatch || node.execution.stateful ||
        !node.execution.time_domain_id.empty()) {
        j["execution"] = node.execution;
    }
}

void from_json(const nlohmann::json& j, Node& node) {
    require_arrays(j, {"inputs", "outputs"});
    require_enum(j, "activation_mode", {"exec_action", "pure_data"});
    for (const auto* field : {"language", "execution"})
        if (j.contains(field) && !j.at(field).is_object())
            throw std::invalid_argument("node field must be an object");
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    node.id = j.value("id", "");
    node.manifest_node_id = j.value("manifest_node_id", "");
    node.display_name = j.value("display_name", "");
    node.plugin_id = j.value("plugin_id", "");
    node.plugin_version = j.value("plugin_version", "");
    node.abi_version = j.value("abi_version", "");
    node.contract_version = j.value("contract_version", 1U);
    node.adapter_id = j.value("adapter_id", "");
    node.adapter_version = j.value("adapter_version", "");
    node.dataset_mapping_id = j.value("dataset_mapping_id", "");
    node.input_mode = j.value("input_mode", "");
    node.streaming_mode = j.value("streaming_mode", "");
    node.activation_mode =
        node_activation_mode_from_string(j.value("activation_mode", "exec_action"));
    node.inputs.clear();
    node.outputs.clear();
    if (auto it = j.find("inputs"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            Pin pin;
            from_json(item, pin);
            node.inputs.push_back(std::move(pin));
        }
    }
    if (auto it = j.find("outputs"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            Pin pin;
            from_json(item, pin);
            node.outputs.push_back(std::move(pin));
        }
    }
    if (auto it = j.find("metadata"); it != j.end()) {
        from_json(*it, node.metadata);
    }
    if (auto it = j.find("control"); it != j.end()) {
        from_json(*it, node.control);
    }
    node.language = LanguageNodeSpec{};
    if (auto it = j.find("language"); it != j.end() && it->is_object()) {
        node.language = it->get<LanguageNodeSpec>();
    }
    node.execution = simulation::NodeExecutionSpec{};
    if (auto it = j.find("execution"); it != j.end() && it->is_object()) {
        node.execution = it->get<simulation::NodeExecutionSpec>();
    }
}

bool Edge::operator==(const Edge& rhs) const noexcept {
    return id == rhs.id && from_node_id == rhs.from_node_id && from_pin_id == rhs.from_pin_id &&
           to_node_id == rhs.to_node_id && to_pin_id == rhs.to_pin_id && kind == rhs.kind &&
           field_bindings == rhs.field_bindings;
}

void to_json(nlohmann::json& j, const Edge& edge) {
    j = nlohmann::json{
        {"id", edge.id},
        {"from_node_id", edge.from_node_id},
        {"from_pin_id", edge.from_pin_id},
        {"to_node_id", edge.to_node_id},
        {"to_pin_id", edge.to_pin_id},
        {"kind", std::string(to_string(edge.kind))},
    };
    if (!edge.field_bindings.empty()) {
        j["field_bindings"] = nlohmann::json::array();
        for (const auto& binding : edge.field_bindings) {
            j["field_bindings"].push_back(binding.to_json_value());
        }
    }
}

void from_json(const nlohmann::json& j, Edge& edge) {
    require_enum(j, "kind", {"data", "exec", "event"});
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    edge.id = j.value("id", "");
    edge.from_node_id = j.value("from_node_id", "");
    edge.from_pin_id = j.value("from_pin_id", "");
    edge.to_node_id = j.value("to_node_id", "");
    edge.to_pin_id = j.value("to_pin_id", "");
    edge.kind = edge_kind_from_string(j.value("kind", "data"));
    edge.field_bindings.clear();
    if (auto it = j.find("field_bindings"); it != j.end()) {
        if (!it->is_array()) throw std::invalid_argument("field_bindings must be an array");
        for (const auto& item : *it) {
            auto binding = contracts::FieldBinding::from_json_value(item);
            if (binding.is_error()) throw std::invalid_argument(binding.status().message());
            edge.field_bindings.push_back(std::move(binding).value());
        }
    }
}

bool GraphMetadata::operator==(const GraphMetadata& rhs) const noexcept {
    return name == rhs.name && version == rhs.version && description == rhs.description &&
           ui == rhs.ui;
}

void to_json(nlohmann::json& j, const GraphControlPolicy& policy) {
    j = nlohmann::json{
        {"version", policy.version},
        {"unhandled_failure", std::string(to_string(policy.unhandled_failure))},
    };
}

void from_json(const nlohmann::json& j, GraphControlPolicy& policy) {
    require_enum(j, "unhandled_failure", {"graph_failed"});
    policy = GraphControlPolicy{};
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    policy.version = j.value("version", 1U);
    policy.unhandled_failure =
        unhandled_failure_policy_from_string(j.value("unhandled_failure", "graph_failed"));
}

bool SubGraph::operator==(const SubGraph& rhs) const noexcept {
    return id == rhs.id && display_name == rhs.display_name && node_ids == rhs.node_ids &&
           edge_ids == rhs.edge_ids && comment == rhs.comment;
}

bool GraphValidationResult::ok() const noexcept {
    for (const auto& diag : diagnostics) {
        if (diag.severity == diagnostics::Severity::kError ||
            diag.severity == diagnostics::Severity::kFatal) {
            return false;
        }
    }
    return true;
}

void GraphValidationResult::add_error(std::string code, std::string message, std::string node_id,
                                      std::string pin_id, std::string field_path,
                                      std::string suggestion) {
    auto diag = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diag.node_id = std::move(node_id);
    diag.pin_id = std::move(pin_id);
    diag.field_path = std::move(field_path);
    diag.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diag));
}

const Node* Graph::find_node(std::string_view node_id) const noexcept {
    auto it = std::find_if(nodes.begin(), nodes.end(),
                           [&](const Node& node) { return node.id == node_id; });
    return it == nodes.end() ? nullptr : &(*it);
}

Node* Graph::find_node(std::string_view node_id) noexcept {
    return const_cast<Node*>(std::as_const(*this).find_node(node_id));
}

const Edge* Graph::find_edge(std::string_view edge_id) const noexcept {
    auto it = std::find_if(edges.begin(), edges.end(),
                           [&](const Edge& edge) { return edge.id == edge_id; });
    return it == edges.end() ? nullptr : &(*it);
}

const Pin* Graph::find_pin(std::string_view node_id, std::string_view pin_id) const noexcept {
    const auto* node = find_node(node_id);
    return node == nullptr ? nullptr : node->find_pin(pin_id);
}

Pin* Graph::find_pin(std::string_view node_id, std::string_view pin_id) noexcept {
    auto* node = find_node(node_id);
    return node == nullptr ? nullptr : node->find_pin(pin_id);
}

bool Graph::add_node(Node node) {
    if (node.id.empty() || find_node(node.id) != nullptr) return false;
    nodes.push_back(std::move(node));
    return true;
}

bool Graph::remove_node(std::string_view node_id) {
    const auto old_size = nodes.size();
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                               [&](const Node& node) { return node.id == node_id; }),
                nodes.end());
    if (nodes.size() == old_size) return false;

    edges.erase(std::remove_if(edges.begin(), edges.end(),
                               [&](const Edge& edge) {
                                   return edge.from_node_id == node_id ||
                                          edge.to_node_id == node_id;
                               }),
                edges.end());
    for (auto& subgraph : subgraphs) {
        subgraph.node_ids.erase(
            std::remove(subgraph.node_ids.begin(), subgraph.node_ids.end(), std::string(node_id)),
            subgraph.node_ids.end());
        std::erase_if(subgraph.edge_ids,
                      [&](const auto& edge_id) { return find_edge(edge_id) == nullptr; });
    }
    return true;
}

bool Graph::add_edge(Edge edge) {
    if (edge.id.empty() || find_edge(edge.id) != nullptr) return false;
    edges.push_back(std::move(edge));
    return true;
}

bool Graph::remove_edge(std::string_view edge_id) {
    const auto old_size = edges.size();
    edges.erase(std::remove_if(edges.begin(), edges.end(),
                               [&](const Edge& edge) { return edge.id == edge_id; }),
                edges.end());
    const bool removed = edges.size() != old_size;
    if (removed)
        for (auto& subgraph : subgraphs) std::erase(subgraph.edge_ids, std::string(edge_id));
    return removed;
}

GraphValidationResult Graph::validate() const {
    GraphValidationResult result;
    if (id.empty()) {
        result.add_error("OO-BLUEPRINT-GRAPH-001", "graph id is required", {}, {}, "id",
                         "Provide a stable graph id for persistence and diagnostics.");
    }
    if (control_policy.version != 1 ||
        control_policy.unhandled_failure != UnhandledFailurePolicy::kGraphFailed) {
        result.add_error("OO-BLUEPRINT-CONTROL-001", "unsupported graph control policy", {}, {},
                         "control_policy",
                         "Use control policy v1 with unhandled_failure=graph_failed.");
    }

    std::unordered_set<std::string> node_ids;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        const auto base = "nodes[" + std::to_string(i) + "]";
        if (node.id.empty()) {
            result.add_error("OO-BLUEPRINT-NODE-001", "node id is required", {}, {}, base + ".id",
                             "Provide a stable node id.");
        } else if (!node_ids.insert(node.id).second) {
            result.add_error("OO-BLUEPRINT-NODE-002", "duplicate node id: " + node.id, node.id, {},
                             base + ".id", "Node ids must be unique inside a graph.");
        }
        if (node.manifest_node_id.empty()) {
            result.add_error("OO-BLUEPRINT-NODE-003", "manifest_node_id is required", node.id, {},
                             base + ".manifest_node_id",
                             "Reference a NodeManifest id instead of embedding SDK private types.");
        }
        validate_pins(node, i, result);

        if (execution_model == GraphExecutionModel::kHybridToken &&
            node.activation_mode == NodeActivationMode::kExecAction &&
            node.control.kind == ControlNodeKind::kNone) {
            const bool has_exec_input =
                std::any_of(node.inputs.begin(), node.inputs.end(), [](const auto& pin) {
                    return pin.direction == PinDirection::kInput && pin.kind == PinKind::kExec;
                });
            if (!has_exec_input) {
                result.add_error("OO-BLUEPRINT-CONTROL-002",
                                 "external action node requires an execution input", node.id, {},
                                 base + ".inputs",
                                 "Declare an execution input in the package interface.");
            }

            bool has_success = false;
            bool has_failure = false;
            std::unordered_set<std::string> outcome_ids;
            for (std::size_t output_index = 0; output_index < node.outputs.size(); ++output_index) {
                const auto& pin = node.outputs[output_index];
                if (pin.kind != PinKind::kExec) continue;
                const auto field_path =
                    base + ".outputs[" + std::to_string(output_index) + "].exec";
                if (pin.exec.outcome_id.empty() ||
                    pin.exec.outcome_class == ExecOutcomeClass::kNone) {
                    result.add_error("OO-BLUEPRINT-PIN-005",
                                     "exec output requires formal outcome semantics", node.id,
                                     pin.id, field_path,
                                     "Declare outcome_id, outcome_class and terminal behavior.");
                    continue;
                }
                if (!outcome_ids.insert(pin.exec.outcome_id).second) {
                    result.add_error("OO-BLUEPRINT-PIN-006", "duplicate exec outcome id", node.id,
                                     pin.id, field_path + ".outcome_id",
                                     "Outcome ids must be unique inside an action node.");
                }
                if (pin.exec.outcome_class == ExecOutcomeClass::kFailure &&
                    pin.exec.terminal_allowed) {
                    result.add_error("OO-BLUEPRINT-PIN-007",
                                     "failure outcomes cannot terminate silently", node.id, pin.id,
                                     field_path + ".terminal_allowed",
                                     "Route an unconnected failure to graph_failed.");
                }
                has_success = has_success || pin.exec.outcome_class == ExecOutcomeClass::kSuccess;
                has_failure = has_failure || pin.exec.outcome_class == ExecOutcomeClass::kFailure;
            }
            if (!has_success) {
                result.add_error("OO-BLUEPRINT-CONTROL-003",
                                 "external action node requires a declared success outcome",
                                 node.id, {}, base + ".outputs",
                                 "Declare a success outcome; non-terminal outcomes require a "
                                 "connection before running.");
            }
            if (!has_failure) {
                result.add_error("OO-BLUEPRINT-CONTROL-004",
                                 "external action node requires a declared failure outcome",
                                 node.id, {}, base + ".outputs",
                                 "Declare a non-terminal failure outcome; an unconnected failure "
                                 "enters graph_failed.");
            }
        }
    }

    std::unordered_set<std::string> edge_ids;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& edge = edges[i];
        const auto base = "edges[" + std::to_string(i) + "]";
        if (edge.id.empty()) {
            result.add_error("OO-BLUEPRINT-EDGE-001", "edge id is required", {}, {}, base + ".id",
                             "Provide a stable edge id.");
        } else if (!edge_ids.insert(edge.id).second) {
            result.add_error("OO-BLUEPRINT-EDGE-002", "duplicate edge id: " + edge.id, {}, {},
                             base + ".id", "Edge ids must be unique inside a graph.");
        }

        const auto* from_pin = find_pin(edge.from_node_id, edge.from_pin_id);
        const auto* to_pin = find_pin(edge.to_node_id, edge.to_pin_id);
        if (from_pin == nullptr) {
            result.add_error("OO-BLUEPRINT-EDGE-003", "edge source pin does not exist",
                             edge.from_node_id, edge.from_pin_id, base + ".from_pin_id",
                             "Connect from an existing output pin.");
        }
        if (to_pin == nullptr) {
            result.add_error("OO-BLUEPRINT-EDGE-004", "edge target pin does not exist",
                             edge.to_node_id, edge.to_pin_id, base + ".to_pin_id",
                             "Connect to an existing input pin.");
        }
        if (from_pin == nullptr || to_pin == nullptr) continue;

        if (from_pin->direction != PinDirection::kOutput) {
            result.add_error("OO-BLUEPRINT-EDGE-005", "edge source must be an output pin",
                             edge.from_node_id, edge.from_pin_id, base + ".from_pin_id",
                             "Reverse the edge or choose an output pin.");
        }
        if (to_pin->direction != PinDirection::kInput) {
            result.add_error("OO-BLUEPRINT-EDGE-006", "edge target must be an input pin",
                             edge.to_node_id, edge.to_pin_id, base + ".to_pin_id",
                             "Reverse the edge or choose an input pin.");
        }
        const auto edge_pin_kind = edge.kind == EdgeKind::kExec    ? PinKind::kExec
                                   : edge.kind == EdgeKind::kEvent ? PinKind::kEvent
                                                                   : PinKind::kData;
        if (from_pin->kind != edge_pin_kind || to_pin->kind != edge_pin_kind) {
            result.add_error("OO-BLUEPRINT-EDGE-007", "edge kind does not match connected pins",
                             edge.from_node_id, edge.from_pin_id, base + ".kind",
                             "Use data, exec, or event edges with matching pin kinds.");
        }
    }

    std::unordered_set<std::string> subgraph_ids;
    for (std::size_t i = 0; i < subgraphs.size(); ++i) {
        const auto& subgraph = subgraphs[i];
        const auto base = "subgraphs[" + std::to_string(i) + "]";
        if (subgraph.id.empty()) {
            result.add_error("OO-BLUEPRINT-SUBGRAPH-001", "subgraph id is required", {}, {},
                             base + ".id", "Provide a stable subgraph id.");
        }
        if (!subgraph.id.empty() && !subgraph_ids.insert(subgraph.id).second)
            result.add_error("OO-BLUEPRINT-SUBGRAPH-004", "duplicate subgraph id", {}, {},
                             base + ".id", "Use a unique id for each editor group.");
        std::unordered_set<std::string> group_nodes;
        for (const auto& node_id : subgraph.node_ids) {
            if (!group_nodes.insert(node_id).second)
                result.add_error("OO-BLUEPRINT-SUBGRAPH-005",
                                 "duplicate node reference in subgraph", node_id, {},
                                 base + ".node_ids", "List each node once inside an editor group.");
            if (!contains_id(nodes, node_id)) {
                result.add_error("OO-BLUEPRINT-SUBGRAPH-002",
                                 "subgraph references missing node: " + node_id, node_id, {},
                                 base + ".node_ids",
                                 "Remove the stale reference or add the node back to the graph.");
            }
        }
        std::unordered_set<std::string> group_edges;
        for (const auto& edge_id : subgraph.edge_ids) {
            if (!group_edges.insert(edge_id).second)
                result.add_error("OO-BLUEPRINT-SUBGRAPH-006",
                                 "duplicate edge reference in subgraph", {}, {}, base + ".edge_ids",
                                 "List each edge once inside an editor group.");
            if (!contains_id(edges, edge_id)) {
                result.add_error("OO-BLUEPRINT-SUBGRAPH-003",
                                 "subgraph references missing edge: " + edge_id, {}, {},
                                 base + ".edge_ids",
                                 "Remove the stale reference or add the edge back to the graph.");
            }
        }
    }

    return result;
}

bool Graph::operator==(const Graph& rhs) const noexcept {
    return id == rhs.id && execution_model == rhs.execution_model &&
           control_policy == rhs.control_policy && metadata == rhs.metadata && nodes == rhs.nodes &&
           edges == rhs.edges && subgraphs == rhs.subgraphs;
}

nlohmann::json Graph::to_json_value() const { return *this; }
Result<Graph> Graph::from_json_value(const nlohmann::json& value) try {
    if (!value.is_object())
        return Result<Graph>::Error(
            Status::Error(ErrorCode::kTypeMismatch, "graph must be an object"));
    auto normalized = value;
    if (!normalized.contains("id") && normalized.contains("graph_id"))
        normalized["id"] = normalized.at("graph_id");
    Graph graph;
    openocean::blueprint::from_json(normalized, graph);
    return Result<Graph>::Ok(std::move(graph));
} catch (const std::exception& error) {
    return Result<Graph>::Error(Status::Error(ErrorCode::kParseError, error.what()));
}
std::string Graph::to_json() const { return GraphSerializer::to_json(*this); }

Graph Graph::from_json(std::string_view json_text) { return GraphSerializer::from_json(json_text); }

void to_json(nlohmann::json& j, const GraphMetadata& metadata) {
    j = nlohmann::json{
        {"name", metadata.name},
        {"version", metadata.version},
        {"description", metadata.description},
        {"ui", metadata.ui},
    };
}

void from_json(const nlohmann::json& j, GraphMetadata& metadata) {
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    metadata.name = j.value("name", "");
    metadata.version = j.value("version", 1U);
    metadata.description = j.value("description", "");
    metadata.ui.clear();
    if (auto it = j.find("ui"); it != j.end() && it->is_object()) {
        metadata.ui = it->get<std::map<std::string, std::string>>();
    }
}

void to_json(nlohmann::json& j, const SubGraph& subgraph) {
    j = nlohmann::json{
        {"id", subgraph.id},
        {"display_name", subgraph.display_name},
        {"node_ids", subgraph.node_ids},
        {"edge_ids", subgraph.edge_ids},
        {"comment", subgraph.comment},
    };
}

void from_json(const nlohmann::json& j, SubGraph& subgraph) {
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    subgraph.id = j.value("id", "");
    subgraph.display_name = j.value("display_name", "");
    subgraph.node_ids.clear();
    subgraph.edge_ids.clear();
    if (auto it = j.find("node_ids"); it != j.end()) subgraph.node_ids = string_array(*it);
    if (auto it = j.find("edge_ids"); it != j.end()) subgraph.edge_ids = string_array(*it);
    subgraph.comment = j.value("comment", "");
}

void to_json(nlohmann::json& j, const Graph& graph) {
    j = nlohmann::json{
        {"id", graph.id},
        {"execution_model", std::string(to_string(graph.execution_model))},
        {"control_policy", graph.control_policy},
        {"metadata", graph.metadata},
        {"nodes", graph.nodes},
        {"edges", graph.edges},
        {"subgraphs", graph.subgraphs},
    };
}

void from_json(const nlohmann::json& j, Graph& graph) {
    require_arrays(j, {"nodes", "edges", "subgraphs"});
    require_enum(j, "execution_model", {"dataflow", "hybrid_token"});
    if (!j.is_object()) throw std::invalid_argument("graph record must be an object");
    graph.id = j.value("id", "");
    graph.execution_model =
        graph_execution_model_from_string(j.value("execution_model", "dataflow"));
    graph.control_policy = GraphControlPolicy{};
    if (auto it = j.find("control_policy"); it != j.end()) {
        from_json(*it, graph.control_policy);
    }
    graph.nodes.clear();
    graph.edges.clear();
    graph.subgraphs.clear();
    if (auto it = j.find("metadata"); it != j.end()) from_json(*it, graph.metadata);
    if (auto it = j.find("nodes"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            Node node;
            from_json(item, node);
            graph.nodes.push_back(std::move(node));
        }
    }
    if (auto it = j.find("edges"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            Edge edge;
            from_json(item, edge);
            graph.edges.push_back(std::move(edge));
        }
    }
    if (auto it = j.find("subgraphs"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            SubGraph subgraph;
            from_json(item, subgraph);
            graph.subgraphs.push_back(std::move(subgraph));
        }
    }
}

std::string GraphSerializer::to_json(const Graph& graph) {
    nlohmann::json j = graph;
    return j.dump();
}

Graph GraphSerializer::from_json(std::string_view json_text) {
    auto parsed = io::parse_json(json_text);
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    auto graph = Graph::from_json_value(parsed.value());
    if (!graph.ok()) throw std::invalid_argument(graph.status().message());
    return std::move(graph).value();
}

}  // namespace blueprint
}  // namespace openocean
