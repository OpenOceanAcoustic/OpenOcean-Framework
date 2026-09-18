#pragma once
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] bool contains_nul(std::string_view text) noexcept;
[[nodiscard]] bool unsafe_relative_path(const fs::path& path);
[[nodiscard]] std::string sanitize_id(std::string_view text);
[[nodiscard]] std::string socket_id(std::string_view pin_id, const core::FieldPath& path);
[[nodiscard]] std::string node_template_id(std::string_view plugin_id,
                                           std::string_view plugin_version,
                                           std::string_view manifest_node_id);
[[nodiscard]] std::string pin_id_for_schema(std::string_view prefix, std::size_t index,
                                            std::size_t count);
[[nodiscard]] std::string default_widget_for_type(std::string_view type);
void add_builtin_socket(BlueprintNodeTemplate& node, std::string pin_id, std::string field_path,
                        SocketDirection direction, std::string schema_id, std::string type_id,
                        std::string value_type, std::string widget, std::string display_name,
                        bool required = false, std::vector<std::string> enum_values = {});
void add_exec_socket(BlueprintNodeTemplate& node, std::string pin_id, SocketDirection direction,
                     std::string display_name,
                     blueprint::ExecOutcomeClass outcome_class = blueprint::ExecOutcomeClass::kNone,
                     bool terminal_allowed = false);
[[nodiscard]] BlueprintNodeTemplate builtin_template(std::string manifest_node_id,
                                                     std::string display_name);
[[nodiscard]] std::vector<BlueprintNodeTemplate> builtin_node_templates();
[[nodiscard]] std::vector<std::string> string_array(const Json& value);
[[nodiscard]] BlueprintSocketDescriptor socket_from_field_json(
    const Json& field, const BlueprintNodeTemplate& node, std::string pin_id,
    SocketDirection direction, std::string schema_id, std::string type_id);
[[nodiscard]] std::unordered_map<std::string, std::vector<Json>> payload_fields_by_schema(
    const plugin::ApkgPackage& package);
void append_plugin_templates(const plugin::ApkgPackage& package,
                             std::vector<BlueprintNodeTemplate>& out);
[[nodiscard]] bool template_matches_node(const BlueprintNodeTemplate& templ,
                                         const blueprint::Node& node);
}  // namespace openocean::app::engine
