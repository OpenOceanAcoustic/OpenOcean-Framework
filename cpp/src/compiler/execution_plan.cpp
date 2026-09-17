#include "openocean/compiler/execution_plan.hpp"

#include <nlohmann/json.hpp>
#include <utility>

#include "openocean/io/json.hpp"

namespace openocean {
namespace compiler {

std::string_view to_string(PlanConnectionResolution resolution) noexcept {
    switch (resolution) {
        case PlanConnectionResolution::kDirectBinding:
            return "direct_binding";
        case PlanConnectionResolution::kDeclarativeMapping:
            return "declarative_mapping";
        case PlanConnectionResolution::kAdapter:
            return "adapter";
        case PlanConnectionResolution::kRejected:
            return "rejected";
        case PlanConnectionResolution::kUnknown:
            return "unknown";
    }
    return "unknown";
}

PlanConnectionResolution plan_connection_resolution_from_string(std::string_view text) noexcept {
    if (text == "direct_binding") return PlanConnectionResolution::kDirectBinding;
    if (text == "declarative_mapping") return PlanConnectionResolution::kDeclarativeMapping;
    if (text == "adapter") return PlanConnectionResolution::kAdapter;
    if (text == "rejected") return PlanConnectionResolution::kRejected;
    return PlanConnectionResolution::kUnknown;
}

std::string_view to_string(OutcomeRouteKind kind) noexcept {
    switch (kind) {
        case OutcomeRouteKind::kExplicitSuccessor:
            return "explicit_successor";
        case OutcomeRouteKind::kGraphFailed:
            return "graph_failed";
        case OutcomeRouteKind::kActivationComplete:
            return "activation_complete";
    }
    return "activation_complete";
}

OutcomeRouteKind outcome_route_kind_from_string(std::string_view text) noexcept {
    if (text == "explicit_successor") return OutcomeRouteKind::kExplicitSuccessor;
    if (text == "graph_failed") return OutcomeRouteKind::kGraphFailed;
    return OutcomeRouteKind::kActivationComplete;
}

bool PlanPinContract::operator==(const PlanPinContract& rhs) const noexcept {
    return pin_id == rhs.pin_id && kind == rhs.kind && schema_id == rhs.schema_id &&
           contract_version == rhs.contract_version && type_id == rhs.type_id &&
           adapter_id == rhs.adapter_id && dataset_mapping_id == rhs.dataset_mapping_id &&
           exec == rhs.exec && contract_schema_json == rhs.contract_schema_json;
}

bool PlanConnectionContract::operator==(const PlanConnectionContract& rhs) const noexcept {
    return resolution == rhs.resolution && upstream_schema_id == rhs.upstream_schema_id &&
           upstream_schema_version == rhs.upstream_schema_version &&
           downstream_schema_id == rhs.downstream_schema_id &&
           downstream_schema_version == rhs.downstream_schema_version &&
           field_bindings == rhs.field_bindings && adapter_id == rhs.adapter_id &&
           adapter_version == rhs.adapter_version && adapter_lossy == rhs.adapter_lossy &&
           adapter_requires_confirmation == rhs.adapter_requires_confirmation;
}

bool PlanNode::operator==(const PlanNode& rhs) const noexcept {
    return node_id == rhs.node_id && manifest_node_id == rhs.manifest_node_id &&
           plugin_id == rhs.plugin_id && plugin_version == rhs.plugin_version &&
           abi_version == rhs.abi_version && contract_version == rhs.contract_version &&
           adapter_id == rhs.adapter_id && adapter_version == rhs.adapter_version &&
           dataset_mapping_id == rhs.dataset_mapping_id && input_mode == rhs.input_mode &&
           streaming_mode == rhs.streaming_mode &&
           configuration_digest == rhs.configuration_digest && inputs == rhs.inputs &&
           outputs == rhs.outputs && control == rhs.control && language == rhs.language &&
           execution == rhs.execution && activation_mode == rhs.activation_mode;
}

bool PlanEdge::operator==(const PlanEdge& rhs) const noexcept {
    return edge_id == rhs.edge_id && from_node_id == rhs.from_node_id &&
           from_pin_id == rhs.from_pin_id && to_node_id == rhs.to_node_id &&
           to_pin_id == rhs.to_pin_id && kind == rhs.kind && schema_id == rhs.schema_id &&
           contract_version == rhs.contract_version && from_type_id == rhs.from_type_id &&
           to_type_id == rhs.to_type_id && connection == rhs.connection;
}

bool ExecutionPlan::empty() const noexcept {
    return id.empty() && graph_id.empty() && nodes.empty() && edges.empty() &&
           topological_order.empty();
}

bool LanguageProgram::empty() const noexcept {
    return root_asset_id.empty() && digest.empty() && callables.empty() && call_sites.empty() &&
           composite_call_sites.empty() && interface_bindings.empty();
}

bool ExecutionPlan::operator==(const ExecutionPlan& rhs) const noexcept {
    return id == rhs.id && graph_id == rhs.graph_id && version == rhs.version &&
           blueprint_authoring_digest == rhs.blueprint_authoring_digest &&
           blueprint_digest == rhs.blueprint_digest &&
           blueprint_revision == rhs.blueprint_revision && execution_model == rhs.execution_model &&
           context_schema_version == rhs.context_schema_version &&
           control_policy == rhs.control_policy && nodes == rhs.nodes && edges == rhs.edges &&
           topological_order == rhs.topological_order && simulation == rhs.simulation &&
           language == rhs.language && control_flow == rhs.control_flow;
}

std::string ExecutionPlan::to_json() const {
    nlohmann::json j = *this;
    return j.dump();
}

ExecutionPlan ExecutionPlan::from_json(std::string_view json_text) {
    ExecutionPlan plan;
    auto j = io::parse_json_or_throw(json_text);
    if (!j.is_object()) throw std::invalid_argument("ExecutionPlan must be a JSON object");
    openocean::compiler::from_json(j, plan);
    return plan;
}

void to_json(nlohmann::json& j, const PlanPinContract& pin) {
    j = nlohmann::json{
        {"pin_id", pin.pin_id},       {"kind", std::string(blueprint::to_string(pin.kind))},
        {"schema_id", pin.schema_id}, {"contract_version", pin.contract_version},
        {"type_id", pin.type_id},
    };
    if (!pin.adapter_id.empty()) j["adapter_id"] = pin.adapter_id;
    if (!pin.dataset_mapping_id.empty()) j["dataset_mapping_id"] = pin.dataset_mapping_id;
    if (!pin.exec.empty()) j["exec"] = pin.exec;
    if (!pin.contract_schema_json.empty()) j["contract_schema_json"] = pin.contract_schema_json;
}

void from_json(const nlohmann::json& j, PlanPinContract& pin) {
    if (!j.is_object()) return;
    pin.pin_id = j.value("pin_id", "");
    pin.kind = blueprint::pin_kind_from_string(j.value("kind", "data"));
    pin.schema_id = j.value("schema_id", "");
    pin.contract_schema_json = j.value("contract_schema_json", "");
    pin.contract_version = j.value("contract_version", 1U);
    pin.type_id = j.value("type_id", "");
    pin.adapter_id = j.value("adapter_id", "");
    pin.dataset_mapping_id = j.value("dataset_mapping_id", "");
    pin.exec = blueprint::ExecPinSemantics{};
    if (auto it = j.find("exec"); it != j.end()) {
        blueprint::from_json(*it, pin.exec);
    }
}

void to_json(nlohmann::json& j, const PlanConnectionContract& connection) {
    j = nlohmann::json{
        {"resolution", std::string(to_string(connection.resolution))},
        {"upstream_schema_id", connection.upstream_schema_id},
        {"upstream_schema_version", connection.upstream_schema_version},
        {"downstream_schema_id", connection.downstream_schema_id},
        {"downstream_schema_version", connection.downstream_schema_version},
        {"adapter_lossy", connection.adapter_lossy},
        {"adapter_requires_confirmation", connection.adapter_requires_confirmation},
    };
    if (!connection.adapter_id.empty()) j["adapter_id"] = connection.adapter_id;
    if (!connection.adapter_version.empty()) j["adapter_version"] = connection.adapter_version;
    if (!connection.field_bindings.empty()) {
        j["field_bindings"] = nlohmann::json::array();
        for (const auto& binding : connection.field_bindings) {
            j["field_bindings"].push_back(binding.to_json_value());
        }
    }
}

void from_json(const nlohmann::json& j, PlanConnectionContract& connection) {
    if (!j.is_object()) return;
    connection.resolution = plan_connection_resolution_from_string(j.value("resolution", ""));
    connection.upstream_schema_id = j.value("upstream_schema_id", "");
    connection.upstream_schema_version = j.value("upstream_schema_version", "");
    connection.downstream_schema_id = j.value("downstream_schema_id", "");
    connection.downstream_schema_version = j.value("downstream_schema_version", "");
    connection.adapter_id = j.value("adapter_id", "");
    connection.adapter_version = j.value("adapter_version", "");
    connection.adapter_lossy = j.value("adapter_lossy", false);
    connection.adapter_requires_confirmation = j.value("adapter_requires_confirmation", false);
    connection.field_bindings.clear();
    if (auto it = j.find("field_bindings"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            auto binding = contracts::FieldBinding::from_json_value(item);
            if (!binding.ok()) throw std::invalid_argument(binding.status().message());
            auto prepared = contracts::prepare_binding_paths(binding.value());
            if (!prepared.ok()) throw std::invalid_argument(prepared.message());
            connection.field_bindings.push_back(std::move(binding).value());
        }
    }
}

void to_json(nlohmann::json& j, const PlanNode& node) {
    j = nlohmann::json{
        {"node_id", node.node_id},
        {"manifest_node_id", node.manifest_node_id},
        {"plugin_id", node.plugin_id},
        {"plugin_version", node.plugin_version},
        {"abi_version", node.abi_version},
        {"contract_version", node.contract_version},
        {"inputs", node.inputs},
        {"outputs", node.outputs},
        {"execution", node.execution},
        {"activation_mode", std::string(blueprint::to_string(node.activation_mode))},
    };
    if (!node.adapter_id.empty()) j["adapter_id"] = node.adapter_id;
    if (!node.adapter_version.empty()) j["adapter_version"] = node.adapter_version;
    if (!node.dataset_mapping_id.empty()) j["dataset_mapping_id"] = node.dataset_mapping_id;
    if (!node.input_mode.empty()) j["input_mode"] = node.input_mode;
    if (!node.streaming_mode.empty()) j["streaming_mode"] = node.streaming_mode;
    if (!node.configuration_digest.empty()) {
        j["configuration_digest"] = node.configuration_digest;
    }
    if (!node.control.empty()) j["control"] = node.control;
    if (!node.language.empty()) j["language"] = node.language;
}

void from_json(const nlohmann::json& j, PlanNode& node) {
    if (!j.is_object()) return;
    node.node_id = j.value("node_id", "");
    node.manifest_node_id = j.value("manifest_node_id", "");
    node.plugin_id = j.value("plugin_id", "");
    node.plugin_version = j.value("plugin_version", "");
    node.abi_version = j.value("abi_version", "");
    node.contract_version = j.value("contract_version", 1U);
    node.adapter_id = j.value("adapter_id", "");
    node.adapter_version = j.value("adapter_version", "");
    node.dataset_mapping_id = j.value("dataset_mapping_id", "");
    node.input_mode = j.value("input_mode", "");
    node.streaming_mode = j.value("streaming_mode", "");
    node.configuration_digest = j.value("configuration_digest", "");
    node.inputs.clear();
    node.outputs.clear();
    if (auto it = j.find("inputs"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            PlanPinContract pin;
            from_json(item, pin);
            node.inputs.push_back(std::move(pin));
        }
    }
    if (auto it = j.find("outputs"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            PlanPinContract pin;
            from_json(item, pin);
            node.outputs.push_back(std::move(pin));
        }
    }
    if (auto it = j.find("control"); it != j.end()) {
        blueprint::from_json(*it, node.control);
    }
    node.language = j.value("language", blueprint::LanguageNodeSpec{});
    node.execution = j.value("execution", simulation::NodeExecutionSpec{});
    node.activation_mode =
        blueprint::node_activation_mode_from_string(j.value("activation_mode", "exec_action"));
}

void to_json(nlohmann::json& j, const CompiledControlSuccessor& value) {
    j = {{"edge_id", value.edge_id},
         {"source_node_id", value.source_node_id},
         {"source_pin_id", value.source_pin_id},
         {"target_node_id", value.target_node_id},
         {"target_pin_id", value.target_pin_id}};
}

void from_json(const nlohmann::json& j, CompiledControlSuccessor& value) {
    value.edge_id = j.value("edge_id", "");
    value.source_node_id = j.value("source_node_id", "");
    value.source_pin_id = j.value("source_pin_id", "");
    value.target_node_id = j.value("target_node_id", "");
    value.target_pin_id = j.value("target_pin_id", "");
}

void to_json(nlohmann::json& j, const CompiledOutcomeRoute& value) {
    j = {
        {"source_node_id", value.source_node_id},
        {"source_pin_id", value.source_pin_id},
        {"outcome_id", value.outcome_id},
        {"outcome_class", std::string(blueprint::to_string(value.outcome_class))},
        {"route_kind", std::string(to_string(value.route_kind))},
        {"successor_edge_id", value.successor_edge_id},
        {"target_node_id", value.target_node_id},
        {"target_pin_id", value.target_pin_id},
    };
}

void from_json(const nlohmann::json& j, CompiledOutcomeRoute& value) {
    value.source_node_id = j.value("source_node_id", "");
    value.source_pin_id = j.value("source_pin_id", "");
    value.outcome_id = j.value("outcome_id", "");
    value.outcome_class =
        blueprint::exec_outcome_class_from_string(j.value("outcome_class", "none"));
    value.route_kind = outcome_route_kind_from_string(j.value("route_kind", "activation_complete"));
    value.successor_edge_id = j.value("successor_edge_id", "");
    value.target_node_id = j.value("target_node_id", "");
    value.target_pin_id = j.value("target_pin_id", "");
}

void to_json(nlohmann::json& j, const CompiledLoop& value) {
    j = {{"node_id", value.node_id},
         {"kind", std::string(blueprint::to_string(value.kind))},
         {"max_iterations", value.max_iterations},
         {"max_elapsed_ms", value.max_elapsed_ms},
         {"parameter_pin_id", value.parameter_pin_id},
         {"condition_pin_id", value.condition_pin_id},
         {"body_pin_id", value.body_pin_id},
         {"continue_pin_id", value.continue_pin_id},
         {"break_pin_id", value.break_pin_id},
         {"completed_pin_id", value.completed_pin_id}};
}

void from_json(const nlohmann::json& j, CompiledLoop& value) {
    value.node_id = j.value("node_id", "");
    value.kind = blueprint::control_node_kind_from_string(j.value("kind", "none"));
    value.max_iterations = j.value("max_iterations", 0ULL);
    value.max_elapsed_ms = j.value("max_elapsed_ms", 0ULL);
    value.parameter_pin_id = j.value("parameter_pin_id", "");
    value.condition_pin_id = j.value("condition_pin_id", "");
    value.body_pin_id = j.value("body_pin_id", "");
    value.continue_pin_id = j.value("continue_pin_id", "continue");
    value.break_pin_id = j.value("break_pin_id", "break");
    value.completed_pin_id = j.value("completed_pin_id", "completed");
}

void to_json(nlohmann::json& j, const CompiledParallelGroup& value) {
    j = {{"group_id", value.group_id},
         {"fork_node_id", value.fork_node_id},
         {"join_node_id", value.join_node_id},
         {"branch_ids", value.branch_ids}};
}

void from_json(const nlohmann::json& j, CompiledParallelGroup& value) {
    value.group_id = j.value("group_id", "");
    value.fork_node_id = j.value("fork_node_id", "");
    value.join_node_id = j.value("join_node_id", "");
    value.branch_ids = j.value("branch_ids", std::vector<std::string>{});
}

void to_json(nlohmann::json& j, const CompiledControlFlow& value) {
    j = {{"entry_node_id", value.entry_node_id},
         {"successors", value.successors},
         {"loops", value.loops},
         {"parallel_groups", value.parallel_groups},
         {"outcome_routes", value.outcome_routes}};
}

void from_json(const nlohmann::json& j, CompiledControlFlow& value) {
    value.entry_node_id = j.value("entry_node_id", "");
    value.successors = j.value("successors", std::vector<CompiledControlSuccessor>{});
    value.loops = j.value("loops", std::vector<CompiledLoop>{});
    value.parallel_groups = j.value("parallel_groups", std::vector<CompiledParallelGroup>{});
    value.outcome_routes = j.value("outcome_routes", std::vector<CompiledOutcomeRoute>{});
}

void to_json(nlohmann::json& j, const PlanEdge& edge) {
    j = nlohmann::json{
        {"edge_id", edge.edge_id},           {"from_node_id", edge.from_node_id},
        {"from_pin_id", edge.from_pin_id},   {"to_node_id", edge.to_node_id},
        {"to_pin_id", edge.to_pin_id},       {"kind", std::string(blueprint::to_string(edge.kind))},
        {"schema_id", edge.schema_id},       {"contract_version", edge.contract_version},
        {"from_type_id", edge.from_type_id}, {"to_type_id", edge.to_type_id},
    };
    if (edge.connection.resolution != PlanConnectionResolution::kUnknown) {
        j["connection"] = edge.connection;
    }
}

void from_json(const nlohmann::json& j, PlanEdge& edge) {
    if (!j.is_object()) return;
    edge.edge_id = j.value("edge_id", "");
    edge.from_node_id = j.value("from_node_id", "");
    edge.from_pin_id = j.value("from_pin_id", "");
    edge.to_node_id = j.value("to_node_id", "");
    edge.to_pin_id = j.value("to_pin_id", "");
    edge.kind = blueprint::edge_kind_from_string(j.value("kind", "data"));
    edge.schema_id = j.value("schema_id", "");
    edge.contract_version = j.value("contract_version", 1U);
    edge.from_type_id = j.value("from_type_id", "");
    edge.to_type_id = j.value("to_type_id", "");
    if (auto it = j.find("connection"); it != j.end()) {
        from_json(*it, edge.connection);
    }
}

void to_json(nlohmann::json& j, const CompiledCallablePortBinding& v) {
    j = {{"public_pin_id", v.public_pin_id},
         {"direction", std::string(blueprint::to_string(v.direction))},
         {"kind", std::string(blueprint::to_string(v.kind))},
         {"schema_id", v.schema_id},
         {"type_id", v.type_id},
         {"internal_node_id", v.internal_node_id},
         {"internal_pin_id", v.internal_pin_id},
         {"path", v.path.to_json()}};
}
void from_json(const nlohmann::json& j, CompiledCallablePortBinding& v) {
    v.public_pin_id = j.value("public_pin_id", "");
    v.direction = blueprint::pin_direction_from_string(j.value("direction", "input"));
    v.kind = blueprint::pin_kind_from_string(j.value("kind", "data"));
    v.schema_id = j.value("schema_id", "");
    v.type_id = j.value("type_id", "");
    v.internal_node_id = j.value("internal_node_id", "");
    v.internal_pin_id = j.value("internal_pin_id", "");
    if (j.contains("path") && j.contains("field_path"))
        throw std::invalid_argument("Duplicate callable path representation");
    auto parsed = j.contains("path") ? core::FieldPath::from_json(j.at("path"))
                                     : core::FieldPath::parse_legacy_dot(j.value("field_path", ""));
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    v.path = std::move(parsed).value();
}
void to_json(nlohmann::json& j, const CompiledCallable& v) {
    j = {{"asset_id", v.asset_id},
         {"asset_digest", v.asset_digest},
         {"signature", v.signature},
         {"nodes", v.nodes},
         {"edges", v.edges},
         {"topological_order", v.topological_order},
         {"state_cells", v.state_cells},
         {"execution_model", std::string(blueprint::to_string(v.execution_model))},
         {"control_flow", v.control_flow},
         {"node_payloads", v.node_payloads},
         {"public_bindings", v.public_bindings},
         {"max_call_depth", v.max_call_depth}};
}
void from_json(const nlohmann::json& j, CompiledCallable& v) {
    v.asset_id = j.value("asset_id", "");
    v.asset_digest = j.value("asset_digest", "");
    v.signature = j.value("signature", blueprint::FunctionSignature{});
    v.nodes = j.value("nodes", std::vector<PlanNode>{});
    v.edges = j.value("edges", std::vector<PlanEdge>{});
    v.topological_order = j.value("topological_order", std::vector<std::string>{});
    v.state_cells = j.value("state_cells", std::vector<blueprint::StateCellSpec>{});
    v.execution_model =
        blueprint::graph_execution_model_from_string(j.value("execution_model", "dataflow"));
    v.control_flow = j.value("control_flow", CompiledControlFlow{});
    v.node_payloads = j.value("node_payloads", std::map<std::string, nlohmann::json>{});
    v.public_bindings = j.value("public_bindings", std::vector<CompiledCallablePortBinding>{});
    v.max_call_depth = j.value("max_call_depth", 64U);
}
void to_json(nlohmann::json& j, const PlanCallSite& v) {
    j = {{"asset_id", v.asset_id},
         {"node_id", v.node_id},
         {"target_asset_id", v.target_asset_id},
         {"interface_asset_id", v.interface_asset_id},
         {"method_id", v.method_id}};
}
void from_json(const nlohmann::json& j, PlanCallSite& v) {
    v.asset_id = j.value("asset_id", "");
    v.node_id = j.value("node_id", "");
    v.target_asset_id = j.value("target_asset_id", "");
    v.interface_asset_id = j.value("interface_asset_id", "");
    v.method_id = j.value("method_id", "");
}
void to_json(nlohmann::json& j, const CompiledPackageDependency& v) {
    j = {{"plugin_id", v.plugin_id},
         {"plugin_version", v.plugin_version},
         {"package_digest", v.package_digest},
         {"interface_hash", v.interface_hash}};
}
void from_json(const nlohmann::json& j, CompiledPackageDependency& v) {
    v.plugin_id = j.value("plugin_id", "");
    v.plugin_version = j.value("plugin_version", "");
    v.package_digest = j.value("package_digest", "");
    v.interface_hash = j.value("interface_hash", "");
}
void to_json(nlohmann::json& j, const CompositeCallSite& v) {
    j = {{"node_id", v.node_id},
         {"asset_id", v.asset_id},
         {"plugin_id", v.plugin_id},
         {"plugin_version", v.plugin_version},
         {"package_digest", v.package_digest},
         {"root_asset_id", v.root_asset_id},
         {"dependency_lock_digest", v.dependency_lock_digest},
         {"dependencies", v.dependencies},
         {"max_call_depth", v.max_call_depth}};
}
void from_json(const nlohmann::json& j, CompositeCallSite& v) {
    v.node_id = j.value("node_id", "");
    v.asset_id = j.value("asset_id", "");
    v.plugin_id = j.value("plugin_id", "");
    v.plugin_version = j.value("plugin_version", "");
    v.package_digest = j.value("package_digest", "");
    v.root_asset_id = j.value("root_asset_id", "");
    v.dependency_lock_digest = j.value("dependency_lock_digest", "");
    v.dependencies = j.value("dependencies", std::vector<CompiledPackageDependency>{});
    v.max_call_depth = j.value("max_call_depth", 64U);
}
void to_json(nlohmann::json& j, const CompiledInterfaceBinding& v) {
    j = {{"interface_asset_id", v.interface_asset_id},
         {"method_id", v.method_id},
         {"implementation_asset_id", v.implementation_asset_id},
         {"implementation_digest", v.implementation_digest}};
}
void from_json(const nlohmann::json& j, CompiledInterfaceBinding& v) {
    v.interface_asset_id = j.value("interface_asset_id", "");
    v.method_id = j.value("method_id", "");
    v.implementation_asset_id = j.value("implementation_asset_id", "");
    v.implementation_digest = j.value("implementation_digest", "");
}
void to_json(nlohmann::json& j, const LanguageProgram& v) {
    j = {{"root_asset_id", v.root_asset_id},
         {"digest", v.digest},
         {"callables", v.callables},
         {"call_sites", v.call_sites},
         {"composite_call_sites", v.composite_call_sites},
         {"interface_bindings", v.interface_bindings}};
}
void from_json(const nlohmann::json& j, LanguageProgram& v) {
    v.root_asset_id = j.value("root_asset_id", "");
    v.digest = j.value("digest", "");
    v.callables = j.value("callables", std::vector<CompiledCallable>{});
    v.call_sites = j.value("call_sites", std::vector<PlanCallSite>{});
    v.composite_call_sites = j.value("composite_call_sites", std::vector<CompositeCallSite>{});
    v.interface_bindings = j.value("interface_bindings", std::vector<CompiledInterfaceBinding>{});
}

void to_json(nlohmann::json& j, const ExecutionPlan& plan) {
    j = nlohmann::json{
        {"id", plan.id},
        {"graph_id", plan.graph_id},
        {"version", plan.version},
        {"blueprint_authoring_digest", plan.blueprint_authoring_digest},
        {"blueprint_digest", plan.blueprint_digest},
        {"blueprint_revision", plan.blueprint_revision},
        {"execution_model", std::string(blueprint::to_string(plan.execution_model))},
        {"context_schema_version", plan.context_schema_version},
        {"control_policy", plan.control_policy},
        {"nodes", plan.nodes},
        {"edges", plan.edges},
        {"topological_order", plan.topological_order},
        {"simulation", plan.simulation},
        {"language", plan.language},
        {"control_flow", plan.control_flow},
    };
}

void from_json(const nlohmann::json& j, ExecutionPlan& plan) {
    if (!j.is_object()) return;
    plan.id = j.value("id", "");
    plan.graph_id = j.value("graph_id", "");
    plan.version = j.value("version", 0U);
    plan.blueprint_authoring_digest = j.value("blueprint_authoring_digest", "");
    plan.blueprint_digest = j.value("blueprint_digest", "");
    plan.blueprint_revision = j.value("blueprint_revision", 0ULL);
    plan.execution_model =
        blueprint::graph_execution_model_from_string(j.value("execution_model", "dataflow"));
    plan.context_schema_version = j.value("context_schema_version", 0U);
    plan.control_policy = j.value("control_policy", blueprint::GraphControlPolicy{});
    plan.nodes.clear();
    plan.edges.clear();
    plan.topological_order.clear();
    if (auto it = j.find("nodes"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            PlanNode node;
            from_json(item, node);
            plan.nodes.push_back(std::move(node));
        }
    }
    if (auto it = j.find("edges"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            PlanEdge edge;
            from_json(item, edge);
            plan.edges.push_back(std::move(edge));
        }
    }
    if (auto it = j.find("topological_order"); it != j.end() && it->is_array()) {
        plan.topological_order = it->get<std::vector<std::string>>();
    }
    plan.simulation = j.value("simulation", simulation::SimulationSpec{});
    plan.language = j.value("language", LanguageProgram{});
    plan.control_flow = j.value("control_flow", CompiledControlFlow{});
}

}  // namespace compiler
}  // namespace openocean
