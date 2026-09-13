#pragma once
#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
#include <nlohmann/json.hpp>
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] const BlueprintSocketDescriptor* find_socket(
    const std::vector<BlueprintNodeTemplate>& templates, const blueprint::Node& node,
    std::string_view pin_id, std::string_view field_path, SocketDirection direction);
[[nodiscard]] std::string unique_node_id(const blueprint::Graph& graph, std::string base);
[[nodiscard]] std::string unique_edge_id(const blueprint::Graph& graph, std::string base);
[[nodiscard]] blueprint::Pin graph_pin(std::string id, blueprint::PinDirection direction,
                                       std::string schema_id, std::string type_id,
                                       blueprint::PinKind kind = blueprint::PinKind::kData);
[[nodiscard]] blueprint::Node make_value_control_node(std::string node_id,
                                                      std::string manifest_node_id,
                                                      std::string display_name, double x,
                                                      double y);
[[nodiscard]] blueprint::Node make_sink_node(std::string node_id, SocketSinkKind kind, double x,
                                             double y);
[[nodiscard]] blueprint::Edge make_field_binding_edge(
    std::string edge_id, std::string source_node_id, std::string source_pin_id,
    std::string target_node_id, std::string target_pin_id, std::string source_field,
    std::string target_field);
[[nodiscard]] Json parse_json_or_string(std::string_view text);
[[nodiscard]] SocketValueKind infer_value_kind(const BlueprintSocketDescriptor& socket);
[[nodiscard]] bool value_kind_compatible(SocketValueKind kind,
                                         const BlueprintSocketDescriptor& socket);
[[nodiscard]] std::string manifest_node_for_value_kind(SocketValueKind kind);
[[nodiscard]] Json default_value_for_kind(SocketValueKind kind,
                                          const BlueprintSocketDescriptor& socket,
                                          std::string_view override_json);
[[nodiscard]] Status validate_control_value(SocketValueKind kind, const Json& value,
                                            const BlueprintSocketDescriptor& socket);
[[nodiscard]] bool artifact_like(const BlueprintSocketDescriptor& socket);
[[nodiscard]] Status validate_sink_kind(SocketSinkKind kind,
                                        const BlueprintSocketDescriptor& socket);
[[nodiscard]] std::string manifest_node_for_sink_kind(SocketSinkKind kind);
[[nodiscard]] std::string input_pin_for_sink_kind(SocketSinkKind kind);
[[nodiscard]] std::string default_sink_path(const BlueprintSocketDescriptor& socket,
                                            SocketSinkKind kind);
[[nodiscard]] bool target_field_already_bound(const blueprint::Graph& graph,
                                              std::string_view target_node_id,
                                              std::string_view target_pin_id,
                                              std::string_view target_field);
[[nodiscard]] bool whole_value_pin_connected(const blueprint::Graph& graph,
                                             std::string_view target_node_id,
                                             std::string_view target_pin_id,
                                             std::string_view target_field);
[[nodiscard]] bool read_json_path_exists(const Json& object, std::string_view path);
[[nodiscard]] Status write_json_path(Json& object, std::string_view path, Json value);
bool socket_contracts_compatible(const BlueprintSocketDescriptor& source, const BlueprintSocketDescriptor& target);
}  // namespace openocean::app::engine
