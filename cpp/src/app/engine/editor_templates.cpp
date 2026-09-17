#include <algorithm>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "diagnostics.hpp"
#include "editor.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/language.hpp"
#include "preparation.hpp"
#include "projects.hpp"
#include "templates.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<std::vector<BlueprintNodeTemplate>> GraphEditor::list_blueprint_node_templates() const {
    auto templates = preparation.list_templates();
    if (templates.ok()) {
        for (auto& item : templates.value()) {
            if (item.plugin_id == "openocean.language") {
                item.category = "language";
            } else if (item.plugin_id == "openocean.builtin") {
                item.category = "compatibility";
            }
        }
    }
    return templates;
}

Result<std::vector<AdapterRecommendation>> GraphEditor::recommend_adapters(
    const std::string& source_schema_id, const std::string& target_schema_id) const {
    if (source_schema_id.empty() || target_schema_id.empty() ||
        source_schema_id.find('\0') != std::string::npos ||
        target_schema_id.find('\0') != std::string::npos) {
        return Result<std::vector<AdapterRecommendation>>::Error(app_status(
            ErrorCode::kInvalidArgument, "source_schema_id and target_schema_id are required",
            "schema_id", "Select a source and target field socket before requesting adapters."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) {
        return Result<std::vector<AdapterRecommendation>>::Error(templates.status());
    }
    std::vector<AdapterRecommendation> out;
    for (const auto& item : templates.value()) {
        if (item.node_role != "adapter" || item.adapter_source_schema_id != source_schema_id ||
            item.adapter_target_schema_id != target_schema_id) {
            continue;
        }
        out.push_back(AdapterRecommendation{
            item.node_template_id,
            item.plugin_id,
            item.plugin_version,
            item.manifest_node_id,
            item.display_name,
            item.adapter_source_schema_id,
            item.adapter_target_schema_id,
            item.adapter_lossless,
            item.adapter_deterministic,
            item.adapter_stateful,
            item.adapter_streaming,
        });
    }
    std::sort(out.begin(), out.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.lossless != rhs.lossless) return lhs.lossless > rhs.lossless;
        if (lhs.deterministic != rhs.deterministic) return lhs.deterministic > rhs.deterministic;
        if (lhs.stateful != rhs.stateful) return lhs.stateful < rhs.stateful;
        return lhs.node_template_id < rhs.node_template_id;
    });
    return Result<std::vector<AdapterRecommendation>>::Ok(std::move(out));
}

Result<std::vector<BlueprintNodeTemplate>> GraphEditor::list_blueprint_node_templates(
    const std::string& project_id) const {
    auto templates = preparation.list_templates();
    if (!templates.ok()) return templates;
    auto assets = projects.list_blueprint_assets(project_id, false);
    if (!assets.ok()) {
        return Result<std::vector<BlueprintNodeTemplate>>::Error(assets.status());
    }
    for (const auto& summary : assets.value()) {
        auto asset = projects.get_blueprint_asset(project_id, summary.asset_id);
        if (!asset.ok()) {
            return Result<std::vector<BlueprintNodeTemplate>>::Error(asset.status());
        }
        if (asset.value().asset_type == "function_blueprint") {
            BlueprintNodeTemplate node;
            node.node_template_id = "language.asset." + summary.asset_id.value() + ".call";
            node.manifest_node_id = "Language.Call";
            node.display_name = "Call " + asset.value().display_name;
            node.plugin_display_name = "OpenOcean Blueprint Project";
            node.plugin_id = "openocean.language";
            node.plugin_version = "1";
            node.abi_version = "pbe05";
            node.language_node_kind = "call";
            node.target_asset_id = summary.asset_id.value();
            const bool pure = asset.value().language.callable.kind ==
                              blueprint::CallableKind::kPureFunction;
            node.activation_mode = pure ? "pure_data" : "exec_action";
            if (!pure) {
                add_exec_socket(node, "in", SocketDirection::kInput, "In");
                add_exec_socket(node, "completed", SocketDirection::kOutput, "Completed",
                                blueprint::ExecOutcomeClass::kSuccess, true);
                add_exec_socket(node, "failed", SocketDirection::kOutput, "Failed",
                                blueprint::ExecOutcomeClass::kFailure, false);
            }
            for (const auto& parameter : asset.value().language.callable.parameters) {
                BlueprintSocketDescriptor socket;
                socket.node_template_id = node.node_template_id;
                socket.pin_id = parameter.id;
                socket.field_path = "value";
                socket.path = core::FieldPath::parse_legacy_dot("value").value();
                socket.socket_id = socket_id(socket.pin_id, socket.path);
                socket.direction =
                    parameter.direction == blueprint::FunctionParameterDirection::kInput
                        ? SocketDirection::kInput
                        : SocketDirection::kOutput;
                socket.schema_id = parameter.schema_id;
                socket.type_id = parameter.type_id;
                socket.value_type = parameter.type_id;
                socket.required = parameter.required;
                socket.widget = default_widget_for_type(parameter.type_id);
                socket.connectable = true;
                socket.group = "Function";
                socket.importance = parameter.required ? "primary" : "normal";
                socket.display_name = parameter.id;
                if (parameter.default_value.has_value()) {
                    socket.default_data = *parameter.default_value;
                    socket.default_value = parameter.default_value->dump();
                }
                node.sockets.push_back(std::move(socket));
            }
            templates.value().push_back(std::move(node));
        } else if (asset.value().asset_type == "blueprint_interface") {
            for (const auto& method : asset.value().language.interface_methods) {
                BlueprintNodeTemplate node;
                node.node_template_id =
                    "language.asset." + summary.asset_id.value() + ".interface." + method.method_id;
                node.manifest_node_id = method.kind == blueprint::InterfaceMethodKind::kEvent
                                            ? "Language.EventEmit"
                                            : "Language.InterfaceCall";
                node.display_name = asset.value().display_name + "." + method.method_id;
                node.plugin_display_name = "OpenOcean Blueprint Project";
                node.plugin_id = "openocean.language";
                node.plugin_version = "1";
                node.abi_version = "pbe05";
                node.language_node_kind = method.kind == blueprint::InterfaceMethodKind::kEvent
                                              ? "event_emit"
                                              : "interface_call";
                node.target_asset_id = summary.asset_id.value();
                node.interface_method_id = method.method_id;
                templates.value().push_back(std::move(node));
            }
        }
    }
    return templates;
}

}  // namespace openocean::app::engine
