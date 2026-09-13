#include "bindings.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "diagnostics.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/edge.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/blueprint/pin.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "templates.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] const BlueprintSocketDescriptor* find_socket(
    const std::vector<BlueprintNodeTemplate>& templates, const blueprint::Node& node,
    std::string_view pin_id, std::string_view field_path, SocketDirection direction) {
    for (const auto& templ : templates) {
        if (!template_matches_node(templ, node)) continue;
        for (const auto& socket : templ.sockets) {
            if (socket.pin_id == pin_id && socket.field_path == field_path &&
                socket.direction == direction) {
                return &socket;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] std::string unique_node_id(const blueprint::Graph& graph, std::string base) {
    base = sanitize_id(base);
    if (graph.find_node(base) == nullptr) return base;
    for (std::size_t i = 2; i < 1000; ++i) {
        const auto candidate = base + "-" + std::to_string(i);
        if (graph.find_node(candidate) == nullptr) return candidate;
    }
    return base + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

[[nodiscard]] std::string unique_edge_id(const blueprint::Graph& graph, std::string base) {
    base = sanitize_id(base);
    if (graph.find_edge(base) == nullptr) return base;
    for (std::size_t i = 2; i < 1000; ++i) {
        const auto candidate = base + "-" + std::to_string(i);
        if (graph.find_edge(candidate) == nullptr) return candidate;
    }
    return base + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

[[nodiscard]] blueprint::Pin graph_pin(std::string id, blueprint::PinDirection direction,
                                       std::string schema_id, std::string type_id,
                                       blueprint::PinKind kind) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = kind;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    pin.contract_version = 1;
    return pin;
}

[[nodiscard]] blueprint::Node make_value_control_node(std::string node_id,
                                                      std::string manifest_node_id,
                                                      std::string display_name, double x,
                                                      double y) {
    blueprint::Node node;
    node.id = std::move(node_id);
    node.manifest_node_id = std::move(manifest_node_id);
    node.display_name = std::move(display_name);
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.contract_version = 1;
    node.activation_mode = blueprint::NodeActivationMode::kPureData;
    node.outputs.push_back(
        graph_pin("value", blueprint::PinDirection::kOutput, "BuiltinValue", "builtin.value"));
    node.metadata.position_x = x;
    node.metadata.position_y = y;
    return node;
}

[[nodiscard]] blueprint::Node make_sink_node(std::string node_id, SocketSinkKind kind, double x,
                                             double y) {
    blueprint::Node node;
    node.id = std::move(node_id);
    node.manifest_node_id = manifest_node_for_sink_kind(kind);
    node.display_name = kind == SocketSinkKind::kSaveArtifact  ? "Save Artifact"
                        : kind == SocketSinkKind::kPlotPreview ? "Plot Preview"
                                                               : "Save JSON";
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.contract_version = 1;
    node.activation_mode = blueprint::NodeActivationMode::kExecAction;
    node.inputs.push_back(graph_pin(input_pin_for_sink_kind(kind), blueprint::PinDirection::kInput,
                                    "BuiltinValue", "builtin.value"));
    node.outputs.push_back(graph_pin("summary", blueprint::PinDirection::kOutput,
                                     "BuiltinSinkSummary", "builtin.sink_summary"));
    node.metadata.position_x = x;
    node.metadata.position_y = y;
    return node;
}

[[nodiscard]] blueprint::Edge make_field_binding_edge(
    std::string edge_id, std::string source_node_id, std::string source_pin_id,
    std::string target_node_id, std::string target_pin_id, std::string source_field,
    std::string target_field) {
    blueprint::Edge edge;
    edge.id = std::move(edge_id);
    edge.from_node_id = std::move(source_node_id);
    edge.from_pin_id = std::move(source_pin_id);
    edge.to_node_id = std::move(target_node_id);
    edge.to_pin_id = std::move(target_pin_id);
    edge.kind = blueprint::EdgeKind::kData;
    // A complete contract connection uses the existing direct-binding Runtime path.
    if (source_field.empty() && target_field.empty()) return edge;
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source =
        contracts::BindingSource::upstream_field(edge.from_node_id, std::move(source_field));
    edge.field_bindings.push_back(std::move(binding));
    return edge;
}

[[nodiscard]] Json parse_json_or_string(std::string_view text) {
    if (text.empty()) return nullptr;
    auto parsed = Json::parse(text, nullptr, false);
    if (!parsed.is_discarded()) return parsed;
    return std::string(text);
}

[[nodiscard]] SocketValueKind infer_value_kind(const BlueprintSocketDescriptor& socket) {
    if (!socket.enum_values.empty() || socket.widget == "select") return SocketValueKind::kEnum;
    if (socket.widget == "checkbox" || socket.value_type == "bool") return SocketValueKind::kBool;
    if (socket.widget == "number" || socket.value_type == "float64" ||
        socket.value_type == "int64") {
        return SocketValueKind::kNumber;
    }
    if (socket.widget == "array" || socket.value_type.find("array") != std::string::npos ||
        socket.value_type.find("tensor") != std::string::npos) {
        return SocketValueKind::kArray;
    }
    if (socket.widget == "json" || socket.widget == "object" || socket.value_type == "json") {
        return SocketValueKind::kJson;
    }
    const auto field = socket.field_path;
    if (socket.widget == "file" || field.find("path") != std::string::npos ||
        field.find("Path") != std::string::npos) {
        return SocketValueKind::kFilePath;
    }
    return SocketValueKind::kString;
}

[[nodiscard]] bool value_kind_compatible(SocketValueKind kind,
                                         const BlueprintSocketDescriptor& socket) {
    const auto inferred = infer_value_kind(socket);
    if (kind == SocketValueKind::kAuto) return true;
    if (kind == inferred) return true;
    if (kind == SocketValueKind::kString && socket.value_type == "string") return true;
    if (kind == SocketValueKind::kJson &&
        (socket.value_type == "json" || socket.widget == "object"))
        return true;
    return false;
}

[[nodiscard]] std::string manifest_node_for_value_kind(SocketValueKind kind) {
    switch (kind) {
        case SocketValueKind::kNumber:
            return "Builtin.Value.Number";
        case SocketValueKind::kString:
            return "Builtin.Value.String";
        case SocketValueKind::kBool:
            return "Builtin.Value.Bool";
        case SocketValueKind::kEnum:
            return "Builtin.Value.Enum";
        case SocketValueKind::kJson:
            return "Builtin.Value.Json";
        case SocketValueKind::kArray:
            return "Builtin.Value.Array";
        case SocketValueKind::kFilePath:
            return "Builtin.Value.FilePath";
        case SocketValueKind::kAuto:
            return "Builtin.Value.Json";
    }
    return "Builtin.Value.Json";
}

[[nodiscard]] Json default_value_for_kind(SocketValueKind kind,
                                          const BlueprintSocketDescriptor& socket,
                                          std::string_view override_json) {
    if (!override_json.empty()) return parse_json_or_string(override_json);
    if (!socket.default_value.empty()) return parse_json_or_string(socket.default_value);
    switch (kind) {
        case SocketValueKind::kNumber:
            return 0.0;
        case SocketValueKind::kString:
            return "";
        case SocketValueKind::kBool:
            return false;
        case SocketValueKind::kEnum:
            return socket.enum_values.empty() ? "" : socket.enum_values.front();
        case SocketValueKind::kJson:
            return Json::object();
        case SocketValueKind::kArray:
            return Json::array();
        case SocketValueKind::kFilePath:
            return "";
        case SocketValueKind::kAuto:
            return Json::object();
    }
    return nullptr;
}

[[nodiscard]] Status validate_control_value(SocketValueKind kind, const Json& value,
                                            const BlueprintSocketDescriptor& socket) {
    if (kind == SocketValueKind::kNumber) {
        if (!value.is_number()) {
            return app_status(ErrorCode::kTypeMismatch, "socket control value must be numeric",
                              "value", "Use a finite number for Number controls.");
        }
        const auto number = value.get<double>();
        if (!std::isfinite(number)) {
            return app_status(ErrorCode::kInvalidArgument, "socket control value must be finite",
                              "value", "Reject NaN and Infinity before creating the control.");
        }
    }
    if (kind == SocketValueKind::kBool && !value.is_boolean()) {
        return app_status(ErrorCode::kTypeMismatch, "socket control value must be boolean", "value",
                          "Use true or false for Bool controls.");
    }
    if ((kind == SocketValueKind::kString || kind == SocketValueKind::kFilePath ||
         kind == SocketValueKind::kEnum) &&
        !value.is_string()) {
        return app_status(ErrorCode::kTypeMismatch, "socket control value must be a string",
                          "value", "Use a JSON string for String, Enum, or FilePath controls.");
    }
    if (kind == SocketValueKind::kEnum && !socket.enum_values.empty()) {
        const auto selected = value.get<std::string>();
        if (std::find(socket.enum_values.begin(), socket.enum_values.end(), selected) ==
            socket.enum_values.end()) {
            return app_status(ErrorCode::kInvalidArgument,
                              "socket enum value is not in enum_values", "value",
                              "Choose one declared enum option from the plugin schema.");
        }
    }
    if (kind == SocketValueKind::kArray && !value.is_array()) {
        return app_status(ErrorCode::kTypeMismatch, "socket control value must be an array",
                          "value", "Use a JSON array for Array controls.");
    }
    return Status::Ok();
}

[[nodiscard]] bool artifact_like(const BlueprintSocketDescriptor& socket) {
    const auto text = socket.field_path + " " + socket.value_type + " " + socket.schema_id;
    return text.find("artifact") != std::string::npos || text.find("Artifact") != std::string::npos;
}

[[nodiscard]] Status validate_sink_kind(SocketSinkKind kind,
                                        const BlueprintSocketDescriptor& socket) {
    if (kind == SocketSinkKind::kSaveArtifact && !artifact_like(socket)) {
        return app_status(ErrorCode::kTypeMismatch,
                          "SaveArtifact sink requires an artifact-like source socket", "sink_kind",
                          "Use SaveJson or PlotPreview for ordinary JSON fields.");
    }
    if (kind == SocketSinkKind::kSaveJson && artifact_like(socket)) {
        return app_status(ErrorCode::kTypeMismatch,
                          "SaveJson sink should not receive artifact descriptors", "sink_kind",
                          "Use SaveArtifact for artifact descriptor sockets.");
    }
    return Status::Ok();
}

[[nodiscard]] std::string manifest_node_for_sink_kind(SocketSinkKind kind) {
    switch (kind) {
        case SocketSinkKind::kSaveJson:
            return "Builtin.Sink.SaveJson";
        case SocketSinkKind::kSaveArtifact:
            return "Builtin.Sink.SaveArtifact";
        case SocketSinkKind::kPlotPreview:
            return "Builtin.Sink.PlotPreview";
    }
    return "Builtin.Sink.SaveJson";
}

[[nodiscard]] std::string input_pin_for_sink_kind(SocketSinkKind kind) {
    return kind == SocketSinkKind::kSaveArtifact ? "artifact" : "data";
}

[[nodiscard]] std::string default_sink_path(const BlueprintSocketDescriptor& socket,
                                            SocketSinkKind kind) {
    const auto base = sanitize_id(socket.field_path);
    switch (kind) {
        case SocketSinkKind::kSaveJson:
            return base + ".json";
        case SocketSinkKind::kSaveArtifact:
            return base + ".artifact.json";
        case SocketSinkKind::kPlotPreview:
            return base + ".preview.json";
    }
    return base + ".json";
}

[[nodiscard]] bool target_field_already_bound(const blueprint::Graph& graph,
                                              std::string_view target_node_id,
                                              std::string_view target_pin_id,
                                              std::string_view target_field) {
    for (const auto& edge : graph.edges) {
        if (edge.to_node_id != target_node_id || edge.to_pin_id != target_pin_id) continue;
        if (edge.kind != blueprint::EdgeKind::kData) continue;
        if (target_field.empty() || edge.field_bindings.empty()) return true;
        for (const auto& binding : edge.field_bindings) {
            if (binding.target_field.empty() || binding.target_field == target_field) return true;
        }
    }
    return false;
}

[[nodiscard]] bool whole_value_pin_connected(const blueprint::Graph& graph,
                                             std::string_view target_node_id,
                                             std::string_view target_pin_id,
                                             std::string_view target_field) {
    if (target_field != "value") return false;
    return std::any_of(graph.edges.begin(), graph.edges.end(), [&](const blueprint::Edge& edge) {
        return edge.to_node_id == target_node_id && edge.to_pin_id == target_pin_id &&
               edge.field_bindings.empty();
    });
}

[[nodiscard]] bool read_json_path_exists(const Json& object, std::string_view path) {
    if (!object.is_object() || path.empty()) return false;
    const Json* cursor = &object;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('.', start);
        const auto part = std::string(
            path.substr(start, end == std::string_view::npos ? path.size() - start : end - start));
        if (part.empty() || !cursor->is_object()) return false;
        const auto it = cursor->find(part);
        if (it == cursor->end()) return false;
        if (end == std::string_view::npos) return true;
        cursor = &(*it);
        start = end + 1U;
    }
    return false;
}

[[nodiscard]] Status write_json_path(Json& object, std::string_view path, Json value) {
    if (!object.is_object() || path.empty()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "field path requires an object and a non-empty path", "field_path",
                          "Use a dot-separated plugin field path.");
    }
    Json* cursor = &object;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('.', start);
        const auto part = std::string(
            path.substr(start, end == std::string_view::npos ? path.size() - start : end - start));
        if (part.empty()) {
            return app_status(ErrorCode::kInvalidArgument, "field path contains an empty segment",
                              "field_path", "Use non-empty dot-separated field names.");
        }
        if (end == std::string_view::npos) {
            (*cursor)[part] = std::move(value);
            return Status::Ok();
        }
        auto& next = (*cursor)[part];
        if (next.is_null()) next = Json::object();
        if (!next.is_object()) {
            return app_status(ErrorCode::kTypeMismatch, "field path traverses a non-object value",
                              "field_path", "Use a valid leaf path from the plugin schema.");
        }
        cursor = &next;
        start = end + 1U;
    }
    return Status::Ok();
}
[[nodiscard]] bool socket_contracts_compatible(const BlueprintSocketDescriptor& source,
                                               const BlueprintSocketDescriptor& target) {
    if (source.socket_kind != "data" || target.socket_kind != "data") return false;
    if (source.field_path.empty() || target.field_path.empty()) {
        return source.field_path.empty() && target.field_path.empty() &&
               !source.schema_id.empty() && source.schema_id == target.schema_id &&
               !source.schema_version.empty() && source.schema_version == target.schema_version &&
               (target.role.empty() || source.role == target.role);
    }
    const bool type_compatible =
        source.schema_id == target.schema_id || source.value_type == target.value_type;
    if (!type_compatible) return false;
    if (!source.shape.empty() && !target.shape.empty() && source.shape != target.shape) {
        return false;
    }
    if (!source.unit.empty() && !target.unit.empty() && source.unit != target.unit) {
        return false;
    }
    for (const auto& required_tag : target.semantic_tags) {
        if (std::find(source.semantic_tags.begin(), source.semantic_tags.end(), required_tag) ==
            source.semantic_tags.end()) {
            return false;
        }
    }
    return true;
}
}  // namespace openocean::app::engine
