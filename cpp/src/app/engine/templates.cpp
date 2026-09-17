#include "templates.hpp"

#include <cctype>
#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "execution.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/blueprint/pin.hpp"
#include "openocean/io/json.hpp"
#include "openocean/plugin/sdk.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool unsafe_relative_path(const fs::path& path) {
    if (path.empty() || path.is_absolute()) return true;
    const auto text = path.generic_string();
    if (contains_nul(text)) return true;
    for (const auto& part : path) {
        if (part == "..") return true;
    }
    return false;
}

[[nodiscard]] std::string sanitize_id(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        if (std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.') {
            out.push_back(raw);
        } else {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.front() == '_') out.erase(out.begin());
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "socket" : out;
}

[[nodiscard]] std::string socket_id(std::string_view pin_id, const core::FieldPath& path) {
    return Json::array({pin_id, path.to_json()}).dump();
}

[[nodiscard]] std::string node_template_id(std::string_view plugin_id,
                                           std::string_view plugin_version,
                                           std::string_view manifest_node_id) {
    if (plugin_id.empty()) return std::string(manifest_node_id);
    return Json::array({plugin_id, plugin_version, manifest_node_id}).dump();
}

[[nodiscard]] std::string pin_id_for_schema(std::string_view prefix, std::size_t index,
                                            std::size_t count) {
    if (count <= 1U) return std::string(prefix);
    return std::string(prefix) + std::to_string(index + 1U);
}

[[nodiscard]] std::string default_widget_for_type(std::string_view type) {
    if (type == "float64" || type == "int64") return "number";
    if (type == "bool") return "checkbox";
    if (type == "json" || type == "array_float64" || type == "tensor_float64" || type == "object" ||
        type == "array") {
        return "json";
    }
    return "text";
}

void add_builtin_socket(BlueprintNodeTemplate& node, std::string pin_id, std::string field_path,
                        SocketDirection direction, std::string schema_id, std::string type_id,
                        std::string value_type, std::string widget, std::string display_name,
                        bool required, std::vector<std::string> enum_values) {
    BlueprintSocketDescriptor socket;
    socket.pin_id = std::move(pin_id);
    socket.field_path = std::move(field_path);
    socket.path = core::FieldPath::parse_legacy_dot(socket.field_path).value();
    socket.socket_id = socket_id(socket.pin_id, socket.path);
    socket.node_template_id = node.node_template_id;
    socket.direction = direction;
    socket.schema_id = std::move(schema_id);
    socket.type_id = std::move(type_id);
    socket.value_type = std::move(value_type);
    socket.widget = std::move(widget);
    socket.display_name = std::move(display_name);
    socket.required = required;
    socket.connectable = true;
    socket.enum_values = std::move(enum_values);
    socket.group = "Builtin";
    socket.importance = required ? "primary" : "normal";
    node.sockets.push_back(std::move(socket));
}

void add_exec_socket(BlueprintNodeTemplate& node, std::string pin_id, SocketDirection direction,
                     std::string display_name, blueprint::ExecOutcomeClass outcome_class,
                     bool terminal_allowed) {
    BlueprintSocketDescriptor socket;
    socket.socket_id = socket_id(pin_id, core::FieldPath{});
    socket.node_template_id = node.node_template_id;
    socket.pin_id = std::move(pin_id);
    socket.field_path = "exec";
    socket.path = core::FieldPath::root();
    socket.direction = direction;
    socket.type_id = "exec";
    socket.value_type = "exec";
    socket.required = direction == SocketDirection::kInput;
    socket.widget = "none";
    socket.group = "Flow";
    socket.display_name = std::move(display_name);
    socket.socket_kind = "exec";
    if (direction == SocketDirection::kOutput &&
        outcome_class != blueprint::ExecOutcomeClass::kNone) {
        socket.outcome_id = socket.pin_id;
        socket.outcome_class = std::string(blueprint::to_string(outcome_class));
        socket.terminal_allowed = terminal_allowed;
        if (outcome_class == blueprint::ExecOutcomeClass::kFailure) {
            socket.default_route = "graph_failed";
        } else if (terminal_allowed) {
            socket.default_route = "activation_complete";
        } else {
            socket.default_route = "explicit_connection_required";
        }
    }
    node.sockets.push_back(std::move(socket));
}

[[nodiscard]] BlueprintNodeTemplate builtin_template(std::string manifest_node_id,
                                                     std::string display_name) {
    BlueprintNodeTemplate out;
    out.node_template_id = node_template_id("openocean.builtin", "0.7.0", manifest_node_id);
    out.manifest_node_id = std::move(manifest_node_id);
    out.display_name = std::move(display_name);
    out.plugin_display_name = "OpenOcean Builtins";
    out.plugin_id = "openocean.builtin";
    out.plugin_version = "0.7.0";
    out.abi_version = "m07";
    return out;
}

[[nodiscard]] std::vector<BlueprintNodeTemplate> builtin_node_templates() {
    std::vector<BlueprintNodeTemplate> templates;
    auto add_value = [&](std::string manifest_node_id, std::string display_name,
                         std::string value_type, std::string widget) {
        auto node = builtin_template(std::move(manifest_node_id), std::move(display_name));
        node.activation_mode = "pure_data";
        add_builtin_socket(node, "value", "value", SocketDirection::kOutput, "BuiltinValue",
                           "builtin.value", std::move(value_type), std::move(widget), "Value",
                           true);
        templates.push_back(std::move(node));
    };
    add_value("Builtin.Value.Number", "Number", "float64", "number");
    add_value("Builtin.Value.String", "String", "string", "text");
    add_value("Builtin.Value.Bool", "Bool", "bool", "checkbox");
    add_value("Builtin.Value.Enum", "Enum", "string", "select");
    add_value("Builtin.Value.Json", "JSON", "json", "json");
    add_value("Builtin.Value.Array", "Array", "array", "array");
    add_value("Builtin.Value.FilePath", "File Path", "string", "text");

    auto save_json = builtin_template("Builtin.Sink.SaveJson", "Save JSON");
    add_builtin_socket(save_json, "data", "value", SocketDirection::kInput, "BuiltinValue",
                       "builtin.value", "json", "json", "Data", true);
    add_builtin_socket(save_json, "summary", "summary", SocketDirection::kOutput,
                       "BuiltinSinkSummary", "builtin.sink_summary", "json", "json", "Summary",
                       true);
    templates.push_back(std::move(save_json));

    auto save_artifact = builtin_template("Builtin.Sink.SaveArtifact", "Save Artifact");
    add_builtin_socket(save_artifact, "artifact", "value", SocketDirection::kInput, "BuiltinValue",
                       "builtin.value", "json", "json", "Artifact", true);
    add_builtin_socket(save_artifact, "summary", "summary", SocketDirection::kOutput,
                       "BuiltinSinkSummary", "builtin.sink_summary", "json", "json", "Summary",
                       true);
    templates.push_back(std::move(save_artifact));

    auto plot = builtin_template("Builtin.Sink.PlotPreview", "Plot Preview");
    add_builtin_socket(plot, "data", "value", SocketDirection::kInput, "BuiltinValue",
                       "builtin.value", "json", "json", "Data", true);
    add_builtin_socket(plot, "summary", "summary", SocketDirection::kOutput, "BuiltinSinkSummary",
                       "builtin.sink_summary", "json", "json", "Summary", true);
    templates.push_back(std::move(plot));

    const auto add_flow = [&](std::string manifest_node_id, std::string display_name,
                              blueprint::ControlNodeKind kind) -> BlueprintNodeTemplate& {
        BlueprintNodeTemplate node;
        node.node_template_id = node_template_id("openocean.flow", "1", manifest_node_id);
        node.manifest_node_id = std::move(manifest_node_id);
        node.display_name = std::move(display_name);
        node.plugin_display_name = "OpenOcean Flow";
        node.plugin_id = "openocean.flow";
        node.plugin_version = "1";
        node.abi_version = "pbe04-context-v1";
        node.category = "flow";
        node.node_role = "flow";
        node.activation_mode = "exec_action";
        node.flow_node_kind = std::string(blueprint::to_string(kind));
        templates.push_back(std::move(node));
        return templates.back();
    };

    auto& flow_entry = add_flow("Flow.Entry", "Entry", blueprint::ControlNodeKind::kEntry);
    add_exec_socket(flow_entry, "out", SocketDirection::kOutput, "Out");

    auto& flow_branch = add_flow("Flow.Branch", "Branch", blueprint::ControlNodeKind::kIf);
    add_exec_socket(flow_branch, "in", SocketDirection::kInput, "In");
    add_builtin_socket(flow_branch, "condition", "value", SocketDirection::kInput,
                       "openocean.flow.bool.v1", "bool", "bool", "checkbox", "Condition", true);
    add_exec_socket(flow_branch, "then", SocketDirection::kOutput, "Then");
    add_exec_socket(flow_branch, "else", SocketDirection::kOutput, "Else");

    auto& flow_sequence =
        add_flow("Flow.Sequence", "Sequence", blueprint::ControlNodeKind::kSequence);
    add_exec_socket(flow_sequence, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_sequence, "01", SocketDirection::kOutput, "Then 1");
    add_exec_socket(flow_sequence, "02", SocketDirection::kOutput, "Then 2");
    add_exec_socket(flow_sequence, "03", SocketDirection::kOutput, "Then 3");

    auto& flow_foreach = add_flow("Flow.ForEach", "For Each", blueprint::ControlNodeKind::kForEach);
    add_exec_socket(flow_foreach, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_foreach, "continue", SocketDirection::kInput, "Continue");
    add_exec_socket(flow_foreach, "break", SocketDirection::kInput, "Break");
    add_builtin_socket(flow_foreach, "items", "value", SocketDirection::kInput,
                       "openocean.flow.array.v1", "json", "array", "array", "Items", true);
    add_exec_socket(flow_foreach, "body", SocketDirection::kOutput, "Body");
    add_exec_socket(flow_foreach, "completed", SocketDirection::kOutput, "Completed");
    add_builtin_socket(flow_foreach, "item", "value", SocketDirection::kOutput,
                       "openocean.flow.item.v1", "json", "json", "json", "Item", true);
    add_builtin_socket(flow_foreach, "index", "value", SocketDirection::kOutput,
                       "openocean.flow.index.v1", "int64", "int64", "number", "Index", true);

    auto& flow_while = add_flow("Flow.While", "While", blueprint::ControlNodeKind::kWhile);
    add_exec_socket(flow_while, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_while, "continue", SocketDirection::kInput, "Continue");
    add_exec_socket(flow_while, "break", SocketDirection::kInput, "Break");
    add_builtin_socket(flow_while, "condition", "value", SocketDirection::kInput,
                       "openocean.flow.bool.v1", "bool", "bool", "checkbox", "Condition", true);
    add_exec_socket(flow_while, "body", SocketDirection::kOutput, "Body");
    add_exec_socket(flow_while, "completed", SocketDirection::kOutput, "Completed");

    auto& flow_continue =
        add_flow("Flow.Continue", "Continue", blueprint::ControlNodeKind::kContinue);
    add_exec_socket(flow_continue, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_continue, "out", SocketDirection::kOutput, "Out");

    auto& flow_break = add_flow("Flow.Break", "Break", blueprint::ControlNodeKind::kBreak);
    add_exec_socket(flow_break, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_break, "out", SocketDirection::kOutput, "Out");

    auto& flow_phi = add_flow("Flow.Phi", "Phi", blueprint::ControlNodeKind::kPhi);
    add_exec_socket(flow_phi, "then_exec", SocketDirection::kInput, "Then");
    add_exec_socket(flow_phi, "else_exec", SocketDirection::kInput, "Else");
    add_builtin_socket(flow_phi, "then_value", "value", SocketDirection::kInput,
                       "openocean.flow.value.v1", "json", "json", "json", "Then Value", false);
    add_builtin_socket(flow_phi, "else_value", "value", SocketDirection::kInput,
                       "openocean.flow.value.v1", "json", "json", "json", "Else Value", false);
    add_exec_socket(flow_phi, "out", SocketDirection::kOutput, "Out");
    add_builtin_socket(flow_phi, "value", "value", SocketDirection::kOutput,
                       "openocean.flow.value.v1", "json", "json", "json", "Value", true);

    auto& flow_return = add_flow("Flow.Return", "Return", blueprint::ControlNodeKind::kReturn);
    add_exec_socket(flow_return, "in", SocketDirection::kInput, "In");

    auto& parallel_fork =
        add_flow("Flow.ParallelFork", "Parallel Fork", blueprint::ControlNodeKind::kParallelFork);
    add_exec_socket(parallel_fork, "in", SocketDirection::kInput, "In");
    add_exec_socket(parallel_fork, "branch_a", SocketDirection::kOutput, "Branch A");
    add_exec_socket(parallel_fork, "branch_b", SocketDirection::kOutput, "Branch B");

    auto& parallel_join =
        add_flow("Flow.ParallelJoin", "Parallel Join", blueprint::ControlNodeKind::kParallelJoin);
    add_exec_socket(parallel_join, "branch_a", SocketDirection::kInput, "Branch A");
    add_exec_socket(parallel_join, "branch_b", SocketDirection::kInput, "Branch B");
    add_exec_socket(parallel_join, "completed", SocketDirection::kOutput, "Completed");

    const auto add_language = [&](std::string manifest_node_id, std::string display_name,
                                  std::string language_kind) {
        BlueprintNodeTemplate node;
        node.node_template_id = node_template_id("openocean.language", "1", manifest_node_id);
        node.manifest_node_id = std::move(manifest_node_id);
        node.display_name = std::move(display_name);
        node.plugin_display_name = "OpenOcean Blueprint Language";
        node.plugin_id = "openocean.language";
        node.plugin_version = "1";
        node.abi_version = "pbe05";
        node.language_node_kind = std::move(language_kind);
        templates.push_back(std::move(node));
    };
    add_language("Language.Entry", "Entry", "entry");
    add_language("Language.Return", "Return", "return");
    add_language("Language.Call", "Call Function", "call");
    add_language("Language.InterfaceCall", "Call Interface", "interface_call");
    add_language("Language.EventEntry", "Event Entry", "event_entry");
    add_language("Language.EventEmit", "Emit Event", "event_emit");
    add_language("Language.StateRead", "Read State", "state_read");
    add_language("Language.StateWrite", "Write State", "state_write");
    return templates;
}

[[nodiscard]] std::vector<std::string> string_array(const Json& value) {
    std::vector<std::string> out;
    if (!value.is_array()) return out;
    for (const auto& item : value) {
        if (item.is_string()) out.push_back(item.get<std::string>());
    }
    return out;
}

[[nodiscard]] BlueprintSocketDescriptor socket_from_field_json(
    const Json& field, const BlueprintNodeTemplate& node, std::string pin_id,
    SocketDirection direction, std::string schema_id, std::string type_id) {
    BlueprintSocketDescriptor out;
    out.node_template_id = node.node_template_id;
    out.pin_id = std::move(pin_id);
    out.field_path = field.value("id", std::string{});
    auto parsed_path = field.contains("path") ? core::FieldPath::from_json(field.at("path"))
                                              : core::FieldPath::parse_legacy_dot(out.field_path);
    if (!parsed_path.ok()) throw std::invalid_argument(parsed_path.status().message());
    out.path = parsed_path.value();
    out.socket_id = socket_id(out.pin_id, out.path);
    out.direction = direction;
    out.schema_id = std::move(schema_id);
    out.type_id = std::move(type_id);
    out.value_type = field.value("type", std::string{"unknown"});
    out.unit = field.value("unit", std::string{});
    if (field.contains("min") && field.at("min").is_number())
        out.min = field.at("min").get<double>();
    if (field.contains("max") && field.at("max").is_number())
        out.max = field.at("max").get<double>();
    out.shape = field.value("shape", std::vector<int>{});
    out.semantic_tags = string_array(field.value("semantic_tags", Json::array()));
    out.required = field.value("required", false);
    out.default_value = field.value("default_value", std::string{});
    if (field.contains("default_value_object"))
        out.default_data = field.at("default_value_object");
    else if (field.contains("default"))
        out.default_data = field.at("default");
    else if (!out.default_value.empty()) {
        auto decoded = io::parse_json(out.default_value);
        if (decoded.ok())
            out.default_data = decoded.value();
        else if (out.value_type == "string")
            out.default_data = out.default_value;
        else
            throw std::invalid_argument(decoded.status().message());
    }
    out.enum_values = string_array(field.value("enum_values", Json::array()));
    out.display_name = field.value("display_name", out.field_path);
    out.description = field.value("description", std::string{});
    if (auto editor = field.find("editor"); editor != field.end() && editor->is_object()) {
        out.widget = editor->value("widget", default_widget_for_type(out.value_type));
        out.group = editor->value("group", std::string{"General"});
        out.importance = editor->value("importance", std::string{});
        out.connectable = editor->value("connectable", true);
        if (out.display_name.empty())
            out.display_name = editor->value("display_name", out.field_path);
    } else {
        out.widget = default_widget_for_type(out.value_type);
        out.group = "General";
        out.importance.clear();
        out.connectable = true;
    }
    if (out.importance.empty()) {
        out.importance = out.required ? "primary" : "normal";
    }
    return out;
}

[[nodiscard]] std::unordered_map<std::string, std::vector<Json>> payload_fields_by_schema(
    const plugin::ApkgPackage& package) {
    std::unordered_map<std::string, std::vector<Json>> fields_by_schema;
    for (const auto& file : package.files) {
        const auto parsed = io::parse_json(file.content);
        if (!parsed.ok()) continue;  // Package also contains non-JSON runtime files.
        const Json json = parsed.value();
        if (!json.is_object()) continue;
        const auto schema_id = json.value("schema_id", std::string{});
        if (schema_id.empty()) continue;
        if (auto fields = json.find("fields"); fields != json.end() && fields->is_array()) {
            fields_by_schema[schema_id] = fields->get<std::vector<Json>>();
            continue;
        }
        if (auto canonical = json.find("canonical_schema");
            canonical != json.end() && canonical->is_object()) {
            if (auto fields = canonical->find("fields");
                fields != canonical->end() && fields->is_array()) {
                fields_by_schema.emplace(schema_id, fields->get<std::vector<Json>>());
            }
        }
    }
    return fields_by_schema;
}

void append_plugin_templates(const plugin::ApkgPackage& package,
                             std::vector<BlueprintNodeTemplate>& out) {
    const auto fields_by_schema = payload_fields_by_schema(package);
    std::unordered_map<std::string, plugin::PackageNodeContract> package_nodes;
    std::string package_execution_kind = "unknown";
    for (const auto& file : package.files) {
        if (file.relative_path.generic_string() != "package-spec.json") continue;
        auto spec = plugin::plugin_package_spec_from_json(file.content);
        if (spec.is_error()) continue;
        package_execution_kind = std::string(plugin::to_string(spec.value().execution.kind));
        for (const auto& contract : spec.value().nodes) {
            package_nodes.emplace(contract.node_id, contract);
        }
        break;
    }
    for (const auto& manifest_node : package.manifest.nodes) {
        BlueprintNodeTemplate node;
        node.node_template_id = node_template_id(package.manifest.plugin_id,
                                                 package.manifest.version, manifest_node.id);
        node.manifest_node_id = manifest_node.id;
        node.display_name = manifest_node.display_name;
        node.plugin_display_name =
            package.manifest.name.empty() ? package.manifest.plugin_id : package.manifest.name;
        node.plugin_id = package.manifest.plugin_id;
        node.plugin_version = package.manifest.version;
        node.abi_version = package.manifest.abi_version;
        node.package_execution_kind = package_execution_kind;
        if (const auto contract = package_nodes.find(manifest_node.id);
            contract != package_nodes.end()) {
            node.node_role = std::string(plugin::to_string(contract->second.role));
            node.activation_mode = std::string(plugin::to_string(contract->second.activation_mode));
            node.category = node.node_role == "sink" || node.node_role == "visualization"
                                ? "output"
                                : node.node_role;
            if (contract->second.adapter.has_value()) {
                const auto& adapter = *contract->second.adapter;
                node.adapter_source_schema_id = adapter.source_schema_id;
                node.adapter_target_schema_id = adapter.target_schema_id;
                node.adapter_lossless = adapter.lossless;
                node.adapter_deterministic = adapter.deterministic;
                node.adapter_stateful = adapter.stateful;
                node.adapter_streaming = adapter.streaming;
            }
        }

        const auto append_ports = [&](const auto& schemas, const auto& ports,
                                      SocketDirection direction, const std::string& prefix) {
            const auto append = [&](const std::string& schema_id, const std::string& pin_id,
                                    const std::string& version, const std::string& role,
                                    bool whole) {
                if (whole) {
                    BlueprintSocketDescriptor socket;
                    socket.socket_id = socket_id(pin_id, core::FieldPath{});
                    socket.node_template_id = node.node_template_id;
                    socket.pin_id = pin_id;
                    socket.direction = direction;
                    socket.schema_id = schema_id;
                    socket.schema_version = version;
                    socket.role = role;
                    socket.type_id = schema_id + ".payload";
                    socket.value_type = "object";
                    socket.display_name = pin_id;
                    socket.required = direction == SocketDirection::kInput;
                    socket.widget = "none";
                    node.sockets.push_back(std::move(socket));
                }
                const auto fields = fields_by_schema.find(schema_id);
                if (fields == fields_by_schema.end()) return;
                for (const auto& field : fields->second) {
                    auto socket = socket_from_field_json(field, node, pin_id, direction, schema_id,
                                                         schema_id + ".payload");
                    socket.schema_version = version;
                    if (whole) {
                        // Inspect internals without exploding one object into competing pins.
                        socket.connectable = false;
                        socket.required = false;
                        socket.importance = "advanced";
                        socket.default_value.clear();
                    }
                    if (!socket.field_path.empty()) node.sockets.push_back(std::move(socket));
                }
            };
            if (!ports.empty()) {
                for (const auto& port : ports)
                    append(port.schema_id, port.id, port.schema_version, port.role, true);
            } else {
                for (std::size_t i = 0; i < schemas.size(); ++i)
                    append(schemas[i], pin_id_for_schema(prefix, i, schemas.size()), "", "", false);
            }
        };
        append_ports(manifest_node.input_schemas, manifest_node.input_ports,
                     SocketDirection::kInput, "input");
        append_ports(manifest_node.output_schemas, manifest_node.output_ports,
                     SocketDirection::kOutput, "output");
        for (const auto& schema_id : manifest_node.parameter_schemas) {
            const auto fields = fields_by_schema.find(schema_id);
            if (fields == fields_by_schema.end()) continue;
            for (const auto& field : fields->second) {
                auto socket = socket_from_field_json(field, node, "parameters:" + schema_id,
                                                     SocketDirection::kInput, schema_id,
                                                     schema_id + ".payload");
                socket.socket_kind = "parameter";
                socket.connectable = false;
                if (!socket.field_path.empty()) node.sockets.push_back(std::move(socket));
            }
        }
        if (node.activation_mode == "exec_action") {
            add_exec_socket(node, "in", SocketDirection::kInput, "In");
            const auto contract = package_nodes.find(manifest_node.id);
            if (contract != package_nodes.end()) {
                for (const auto& outcome : contract->second.exec_outcomes) {
                    add_exec_socket(node, outcome.outcome_id, SocketDirection::kOutput,
                                    outcome.display_name, outcome.outcome_class,
                                    outcome.terminal_allowed);
                }
            }
        }
        out.push_back(std::move(node));
    }
}

[[nodiscard]] bool template_matches_node(const BlueprintNodeTemplate& templ,
                                         const blueprint::Node& node) {
    if (templ.manifest_node_id != node.manifest_node_id) return false;
    if (!node.plugin_id.empty() && templ.plugin_id != node.plugin_id) return false;
    if (!node.plugin_version.empty() && templ.plugin_version != node.plugin_version) return false;
    return true;
}
}  // namespace openocean::app::engine
