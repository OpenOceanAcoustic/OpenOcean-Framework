#include "openocean/app/openocean_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
#include "preparation.hpp"
#include "execution.hpp"
#include "plugins.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> RunPreparation::list_templates() const {
        auto out = builtin_node_templates();
        auto plugins = plugin::list_installed_plugins(config.plugin_store_root);
        if (plugins.is_error()) {
            if (plugins.status().code() == ErrorCode::kFileNotFound) {
                return Result<std::vector<BlueprintNodeTemplate>>::Ok(std::move(out));
            }
            return Result<std::vector<BlueprintNodeTemplate>>::Error(plugins.status());
        }
        for (const auto& entry : plugins.value()) {
            auto package = plugin::inspect_apkg_package(entry.install_root);
            if (package.is_error())
                return Result<std::vector<BlueprintNodeTemplate>>::Error(package.status());
            append_plugin_templates(package.value(), out);
        }
        return Result<std::vector<BlueprintNodeTemplate>>::Ok(std::move(out));
    }

[[nodiscard]] Result<ProductCompileCatalog> RunPreparation::build_compile_catalog() const {
        ProductCompileCatalog catalog;
        catalog.options.require_registered_pin_types = true;
        catalog.options.require_external_input_adapters = true;
        catalog.options.enforce_streaming_contracts = true;
        catalog.options.enforce_payload_contracts = true;

        catalog.options.payload_schemas.push_back(builtin_payload_schema("BuiltinValue", "value"));
        catalog.options.payload_schemas.push_back(
            builtin_payload_schema("BuiltinSinkSummary", "summary"));
        std::unordered_set<std::string> schema_ids{"BuiltinValue", "BuiltinSinkSummary"};
        std::map<std::string, std::string> type_schemas{
            {"builtin.value", "BuiltinValue"}, {"builtin.sink_summary", "BuiltinSinkSummary"}};
        const auto remember_type = [&](std::string_view type_id, std::string_view schema_id,
                                       bool reject_conflict) -> Status {
            if (type_id.empty() || schema_id.empty()) return Status::Ok();
            const auto [found, inserted] =
                type_schemas.emplace(std::string(type_id), std::string(schema_id));
            if (reject_conflict && !inserted && found->second != schema_id) {
                return app_status(ErrorCode::kSchemaViolation,
                                  "one pin type id resolves to multiple payload schemas",
                                  "compile_catalog.types." + std::string(type_id),
                                  "Publish unique type ids or one canonical schema binding.");
            }
            return Status::Ok();
        };

        auto plugins = plugin::list_installed_plugins(config.plugin_store_root);
        if (plugins.is_error() && plugins.status().code() != ErrorCode::kFileNotFound) {
            return Result<ProductCompileCatalog>::Error(plugins.status());
        }
        if (plugins.ok()) {
            for (const auto& entry : plugins.value()) {
                auto package = plugin::inspect_apkg_package(entry.install_root);
                if (package.is_error()) {
                    return Result<ProductCompileCatalog>::Error(package.status());
                }
                for (const auto& file : package.value().files) {
                    if (file.relative_path.generic_string() != "package-spec.json") continue;
                    auto spec = plugin::plugin_package_spec_from_json(file.content);
                    if (spec.is_error()) {
                        return Result<ProductCompileCatalog>::Error(spec.status());
                    }
                    const auto& composite = spec.value().execution.composite;
                    if (composite.has_value()) {
                        for (const auto& binding : composite->public_bindings) {
                            const auto remembered =
                                remember_type(binding.type_id, binding.schema_id, true);
                            if (!remembered.ok()) {
                                return Result<ProductCompileCatalog>::Error(remembered);
                            }
                        }
                    }
                    break;
                }
                for (const auto& file : package.value().files) {
                    const auto path = file.relative_path.generic_string();
                    const bool schema_path = path.rfind("schemas/", 0U) == 0U;
                    const bool interface_path = path.rfind("interfaces/", 0U) == 0U;
                    if (file.kind != plugin::GeneratedFileKind::kSchemaJson &&
                        file.kind != plugin::GeneratedFileKind::kInterfaceJson && !schema_path &&
                        !interface_path) {
                        continue;
                    }
                    auto schema = payload_schema_from_file(file);
                    if (schema.is_error()) {
                        return Result<ProductCompileCatalog>::Error(schema.status());
                    }
                    if (schema_ids.insert(schema.value().schema_id).second) {
                        catalog.options.payload_schemas.push_back(std::move(schema).value());
                    }
                }
            }
        }

        auto templates = list_templates();
        if (templates.is_error()) return Result<ProductCompileCatalog>::Error(templates.status());
        for (const auto& node : templates.value()) {
            for (const auto& socket : node.sockets) {
                const auto remembered = remember_type(socket.type_id, socket.schema_id, false);
                if (!remembered.ok()) {
                    return Result<ProductCompileCatalog>::Error(remembered);
                }
            }
        }
        for (const auto& [type_id, schema_id] : type_schemas) {
            types::PinType type;
            type.id = type_id;
            type.schema_id = schema_id;
            type.contract_version = 1;
            auto registered = catalog.types.register_type(std::move(type));
            if (!registered.ok()) {
                const auto& diagnostic = registered.diagnostics.front();
                return Result<ProductCompileCatalog>::Error(
                    app_status(ErrorCode::kSchemaViolation, diagnostic.message,
                               "compile_catalog.types." + type_id, diagnostic.suggestion));
            }
        }
        return Result<ProductCompileCatalog>::Ok(std::move(catalog));
    }

[[nodiscard]] std::vector<diagnostics::Diagnostic> RunPreparation::validate_socket_graph(
        const blueprint::Graph& graph,
        const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads) const {
        std::vector<diagnostics::Diagnostic> diagnostics;
        auto templates = list_templates();
        if (templates.is_error()) {
            diagnostics.push_back(
                diagnostics::Diagnostic::error("OO-APP-SOCKET-001", templates.status().message()));
            diagnostics.back().field_path = "blueprint.node_templates";
            return diagnostics;
        }

        for (const auto& node : graph.nodes) {
            auto payload_it = payloads.find(node.id);
            Json payload_json = Json::object();
            if (payload_it != payloads.end()) {
                payload_json = payload_to_json(payload_it->second);
            }
            for (const auto& templ : templates.value()) {
                if (!template_matches_node(templ, node)) continue;
                for (const auto& socket : templ.sockets) {
                    if (socket.direction != SocketDirection::kInput || !socket.required) continue;
                    if (socket.socket_kind == "exec" &&
                        graph.execution_model != blueprint::GraphExecutionModel::kHybridToken) {
                        continue;
                    }
                    const bool connected =
                        socket.socket_kind == "exec"
                            ? std::any_of(graph.edges.begin(), graph.edges.end(),
                                          [&](const auto& edge) {
                                              return edge.kind == blueprint::EdgeKind::kExec &&
                                                     edge.to_node_id == node.id &&
                                                     edge.to_pin_id == socket.pin_id;
                                          })
                            : target_field_already_bound(graph, node.id, socket.pin_id,
                                                         socket.field_path) ||
                                  whole_value_pin_connected(graph, node.id, socket.pin_id,
                                                            socket.field_path);
                    if (socket.socket_kind == "exec") {
                        if (!connected) {
                            auto diagnostic = diagnostics::Diagnostic::error(
                                "OO-APP-SOCKET-003", "required execution socket is not connected");
                            diagnostic.node_id = node.id;
                            diagnostic.pin_id = socket.pin_id;
                            diagnostic.field_path = "sockets." + socket.socket_id;
                            diagnostic.suggestion =
                                "Connect the action to Flow.Entry or another exec output.";
                            diagnostics.push_back(std::move(diagnostic));
                        }
                        continue;
                    }
                    const bool has_payload = read_json_path_exists(payload_json, socket.field_path);
                    if (!connected && !has_payload && socket.default_value.empty()) {
                        auto diagnostic = diagnostics::Diagnostic::error(
                            "OO-APP-SOCKET-002",
                            "required input socket is not connected and has no payload/default");
                        diagnostic.node_id = node.id;
                        diagnostic.pin_id = socket.pin_id;
                        diagnostic.field_path = "sockets." + socket.socket_id;
                        diagnostic.suggestion =
                            "Connect a value control, adapter, upstream plugin, or provide node "
                            "payload/default.";
                        diagnostics.push_back(std::move(diagnostic));
                    }
                }
            }
        }
        return diagnostics;
    }

[[nodiscard]] compiler::ProgramCompileResult RunPreparation::compile_working_project(
        const compiler::BlueprintProgramCompiler& compiler, const project::BlueprintAsset& root,
        const project::ProjectWorkspace& workspace, const compiler::CompileOptions& options,
        const std::set<std::string>& external_call_targets) const {
        auto registry = workspace.working_registry();
        if (!registry.ok()) {
            compiler::ProgramCompileResult failed;
            failed.diagnostics.push_back(diagnostics::Diagnostic::from_status(registry.status()));
            return failed;
        }
        return compiler.compile(
            root, registry.value(),
            [&](const project::AssetId& asset_id) {
                return workspace.load_working_asset(asset_id);
            },
            options, external_call_targets);
    }

[[nodiscard]] Status RunPreparation::validate_edit(const blueprint::Graph& graph) const {
        auto catalog = build_compile_catalog();
        if (!catalog.ok()) return catalog.status();
        compiler::GraphCompiler compiler(catalog.value().types);
        for (const auto& diagnostic : compiler.validate_edit(graph, catalog.value().options)) {
            if (diagnostic.severity != diagnostics::Severity::kError &&
                diagnostic.severity != diagnostics::Severity::kFatal)
                continue;
            return Status::Error(ErrorCode::kSchemaViolation, diagnostic.message, "app.authoring",
                                 diagnostic.node_id, diagnostic.pin_id, diagnostic.field_path,
                                 diagnostic.suggestion);
        }
        return Status::Ok();
    }


}  // namespace openocean::app::engine
