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
#include "bindings.hpp"
#include "catalog.hpp"
#include "diagnostics.hpp"
#include "document.hpp"
#include "execution.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
#include "plugins.hpp"
#include "preparation.hpp"
#include "resources.hpp"
#include "snapshot.hpp"
#include "templates.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<nlohmann::json> RunPreparation::catalog_description(bool refresh) {
    std::shared_lock store_read(*store_gate);
    if (refresh) package_catalog.invalidate();
    auto source = package_catalog.snapshot();
    if (!source.ok()) return Result<nlohmann::json>::Error(source.status());
    nlohmann::json result{{"identity", source.value()->identity},
                          {"packages", nlohmann::json::array()},
                          {"diagnostics", nlohmann::json::array()}};
    for (const auto& package : source.value()->packages)
        result["packages"].push_back({{"plugin_id", package.manifest.plugin_id},
                                      {"plugin_version", package.manifest.version},
                                      {"package_digest", package.package_digest}});
    for (const auto& diagnostic : source.value()->diagnostics)
        result["diagnostics"].push_back({{"plugin_id", diagnostic.plugin_id},
                                         {"plugin_version", diagnostic.plugin_version},
                                         {"code", to_string(diagnostic.status.code())},
                                         {"message", diagnostic.status.message()}});
    return Result<nlohmann::json>::Ok(std::move(result));
}
[[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> RunPreparation::list_templates_locked()
    const try {
    auto source = package_catalog.snapshot();
    if (!source.ok()) return Result<std::vector<BlueprintNodeTemplate>>::Error(source.status());
    std::lock_guard lock(derived_mutex);
    if (derived_source != source.value()) {
        auto templates = builtin_node_templates();
        for (const auto& package : source.value()->packages)
            append_plugin_templates(package, templates);
        derived_templates = std::move(templates);
        derived_source = source.value();
    }
    return Result<std::vector<BlueprintNodeTemplate>>::Ok(derived_templates);
} catch (const std::exception& error) {
    return Result<std::vector<BlueprintNodeTemplate>>::Error(ErrorCode::kSchemaViolation,
                                                             error.what());
}

[[nodiscard]] Result<std::shared_ptr<const ProductCompileCatalog>>
RunPreparation::build_compile_catalog(
    const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const {
    if (!inspection) {
        return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(
            ErrorCode::kInvalidArgument,
            "Compile catalog requires an exact package inspection closure");
    }
    const auto source = inspection->catalog_snapshot();
    {
        std::lock_guard catalog_lock(catalog_mutex);
        if (compile_catalog && compile_identity == source.identity)
            return Result<std::shared_ptr<const ProductCompileCatalog>>::Ok(compile_catalog);
    }
    ProductCompileCatalog catalog;
    catalog.options.max_nodes = config.performance.compile_nodes;
    catalog.options.max_edges = config.performance.compile_edges;
    catalog.options.max_analysis_bytes = config.performance.compile_bytes;
    catalog.options.timeout_ms = config.performance.compile_timeout_ms;
    catalog.options.require_registered_pin_types = true;
    catalog.options.require_external_input_adapters = true;
    catalog.options.enforce_streaming_contracts = true;
    catalog.options.enforce_payload_contracts = true;

    catalog.options.payload_schemas.push_back(builtin_payload_schema("BuiltinValue", "value"));
    catalog.options.payload_schemas.push_back(
        builtin_payload_schema("BuiltinSinkSummary", "summary"));
    std::unordered_set<std::string> schema_ids{"BuiltinValue", "BuiltinSinkSummary"};
    std::map<std::string, std::string> type_schemas{{"builtin.value", "BuiltinValue"},
                                                    {"builtin.sink_summary", "BuiltinSinkSummary"}};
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

    {
        for (const auto& inspected : source.packages) {
            const auto& package = inspected.get();
            for (const auto& file : package.files) {
                if (file.relative_path.generic_string() != "package-spec.json") continue;
                auto spec = plugin::plugin_package_spec_from_json(file.content);
                if (spec.is_error()) {
                    return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(
                        spec.status());
                }
                const auto& composite = spec.value().execution.composite;
                if (composite.has_value()) {
                    for (const auto& binding : composite->public_bindings) {
                        const auto remembered =
                            remember_type(binding.type_id, binding.schema_id, true);
                        if (!remembered.ok()) {
                            return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(
                                remembered);
                        }
                    }
                }
                break;
            }
            for (const auto& file : package.files) {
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
                    return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(
                        schema.status());
                }
                const auto canonical_payload_type =
                    remember_type(schema.value().schema_id + ".payload",
                                  schema.value().schema_id, true);
                if (!canonical_payload_type.ok()) {
                    return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(
                        canonical_payload_type);
                }
                if (schema_ids.insert(schema.value().schema_id).second) {
                    catalog.options.payload_schemas.push_back(std::move(schema).value());
                }
            }
        }
    }

    auto templates = builtin_node_templates();
    for (const auto& package : source.packages) append_plugin_templates(package.get(), templates);
    for (const auto& node : templates) {
        for (const auto& socket : node.sockets) {
            const auto remembered = remember_type(socket.type_id, socket.schema_id, false);
            if (!remembered.ok()) {
                return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(remembered);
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
            return Result<std::shared_ptr<const ProductCompileCatalog>>::Error(
                app_status(ErrorCode::kSchemaViolation, diagnostic.message,
                           "compile_catalog.types." + type_id, diagnostic.suggestion));
        }
    }
    auto published = std::make_shared<const ProductCompileCatalog>(std::move(catalog));
    {
        std::lock_guard catalog_lock(catalog_mutex);
        if (compile_catalog && compile_identity == source.identity)
            return Result<std::shared_ptr<const ProductCompileCatalog>>::Ok(compile_catalog);
        compile_identity = source.identity;
        compile_catalog = published;
    }
    return Result<std::shared_ptr<const ProductCompileCatalog>>::Ok(std::move(published));
}

Status RunPreparation::inspect_compile_packages(
    const blueprint::Graph& graph,
    const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const {
    if (!inspection)
        return app_status(ErrorCode::kInvalidArgument, "Package inspection closure is missing",
                          "compile_catalog", "Create one inspection session per preparation.");
    std::shared_lock store_read(*store_gate);
    std::set<std::pair<std::string, std::string>> visited;
    std::deque<std::pair<std::string, std::string>> pending;
    for (const auto& node : graph.nodes) {
        if (node.plugin_id.empty() || node.plugin_id == "openocean.builtin" ||
            node.plugin_id == "openocean.flow" || node.plugin_id == "openocean.language") {
            continue;
        }
        pending.emplace_back(node.plugin_id, node.plugin_version);
    }
    while (!pending.empty()) {
        auto [plugin_id, plugin_version] = std::move(pending.front());
        pending.pop_front();
        if (!visited.emplace(plugin_id, plugin_version).second) continue;
        if (visited.size() > 256U) {
            return app_status(ErrorCode::kResourceExhausted,
                              "compile dependency closure exceeds 256 packages",
                              "compile_catalog.packages",
                              "Split the workflow into smaller immutable package closures.");
        }
        plugin::RuntimeResolveOptions options;
        options.inspection = inspection;
        options.plugin_store_root = config.plugin_store_root;
        options.plugin_id = plugin_id;
        options.plugin_version = plugin_version;
        auto kind = plugin::resolve_package_execution_kind(options);
        if (!kind.ok()) {
            // Legacy packages without PackageSpec are already present in the
            // exact inspection session and retain their existing runtime path.
            if (kind.status().code() == ErrorCode::kFieldMissing) continue;
            return kind.status();
        }
        if (kind.value() == plugin::PackageExecutionKind::kBlueprintProgram) {
            auto composite = plugin::resolve_composite_package(options);
            if (!composite.ok()) return composite.status();
            for (const auto& dependency : composite.value().dependencies) {
                pending.emplace_back(dependency.plugin_id, dependency.plugin_version);
            }
        }
    }
    return Status::Ok();
}

Status RunPreparation::inspect_project_packages(
    const project::ProjectWorkspace& workspace, const project::AssetId& root_asset_id,
    const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const {
    auto registry = workspace.working_registry();
    if (!registry.ok()) return registry.status();
    std::deque<project::AssetId> pending{root_asset_id};
    std::set<project::AssetId> visited;
    while (!pending.empty()) {
        auto asset_id = std::move(pending.front());
        pending.pop_front();
        if (!visited.insert(asset_id).second) continue;
        const auto* entry = registry.value().find(asset_id);
        if (!entry || entry->deleted)
            return app_status(ErrorCode::kFileNotFound,
                              "compile closure references a missing project asset",
                              "asset.dependencies", "Restore or remove the missing dependency.");
        auto asset = workspace.load_working_asset(asset_id);
        if (!asset.ok()) return asset.status();
        auto inspected = inspect_compile_packages(asset.value().document.graph, inspection);
        if (!inspected.ok()) return inspected;
        for (const auto& dependency : entry->dependencies) pending.push_back(dependency);
    }
    return Status::Ok();
}

void RunPreparation::invalidate_catalog() {
    package_catalog.invalidate();
    std::lock_guard lock(catalog_mutex);
    compile_identity = nlohmann::json();
    compile_catalog.reset();
    std::lock_guard program_lock(program_cache_mutex);
    program_cache.clear();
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
            auto decoded = payload_to_json(payload_it->second);
            if (!decoded.ok()) {
                auto diagnostic = diagnostics::Diagnostic::error("OO-APP-PAYLOAD-001",
                                                                 decoded.status().message());
                diagnostic.node_id = node.id;
                diagnostics.push_back(std::move(diagnostic));
                continue;
            }
            payload_json = decoded.value();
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
                        : target_field_already_bound(graph, node.id, socket.pin_id, socket.path) ||
                              whole_value_pin_connected(graph, node.id, socket.pin_id, socket.path);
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
                const bool has_payload = read_json_path_exists(payload_json, socket.path);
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
    nlohmann::json catalog_identity;
    {
        std::lock_guard catalog_lock(catalog_mutex);
        catalog_identity = compile_identity;
    }
    std::vector<nlohmann::json> version_records;
    std::deque<project::AssetId> pending{root.asset_id};
    std::set<project::AssetId> visited;
    while (!pending.empty()) {
        auto current = std::move(pending.front());
        pending.pop_front();
        if (!visited.insert(current).second) continue;
        const auto* entry = registry.value().find(current);
        if (entry == nullptr || entry->deleted) continue;
        version_records.push_back({{"asset_id", current.value()},
                                   {"document_digest", entry->document_digest},
                                   {"revision", entry->revision}});
        for (const auto& dependency : entry->dependencies) pending.push_back(dependency);
    }
    std::ranges::sort(version_records, {}, [](const auto& record) {
        return record.at("asset_id").template get<std::string>();
    });
    nlohmann::json version_lock = nlohmann::json::array();
    for (auto& record : version_records) version_lock.push_back(std::move(record));
    auto external = nlohmann::json::array();
    for (const auto& target : external_call_targets) external.push_back(target);
    const auto execution_digest = root.document.compute_execution_digest();
    const auto cache_identity = execution_digest.ok()
        ? identity::fingerprint_value(
              "openocean.callable_compile_cache.v1",
              nlohmann::json{{"execution_digest", execution_digest.value()},
                             {"compile_catalog_identity", std::move(catalog_identity)},
                             {"version_lock", std::move(version_lock)},
                             {"compiler_version", "blueprint-program-compiler.v1"},
                             {"external_call_targets", std::move(external)},
                             {"options", {{"max_nodes", options.max_nodes},
                                          {"max_edges", options.max_edges},
                                          {"max_analysis_bytes", options.max_analysis_bytes},
                                          {"timeout_ms", options.timeout_ms},
                                          {"require_registered_pin_types", options.require_registered_pin_types},
                                          {"require_external_input_adapters", options.require_external_input_adapters},
                                          {"enforce_streaming_contracts", options.enforce_streaming_contracts},
                                          {"enforce_payload_contracts", options.enforce_payload_contracts},
                                          {"lossy_adapter_confirmed", options.lossy_adapter_confirmed},
                                          {"plan_id_prefix", options.plan_id_prefix}}}})
        : Result<hashing::Digest>::Error(execution_digest.status());
    const bool cache_lookup_allowed =
        !options.cancellation.is_cancelled() &&
        (!options.analysis_deadline || std::chrono::steady_clock::now() < *options.analysis_deadline);
    if (cache_identity.ok() && cache_lookup_allowed) {
        const auto key = cache_identity.value().to_hex();
        std::lock_guard cache_lock(program_cache_mutex);
        const auto cached = std::find_if(program_cache.begin(), program_cache.end(),
                                         [&](const auto& item) { return item.key == key; });
        if (cached != program_cache.end()) {
            compiler::ProgramCompileResult hit;
            hit.plan = *cached->plan;
            hit.diagnostics = cached->diagnostics;
            hit.cache_hit = true;
            return hit;
        }
    }
    auto compiled = compiler.compile(
        root, registry.value(),
        [&](const project::AssetId& asset_id) { return workspace.load_working_asset(asset_id); },
        options, external_call_targets);
    if (compiled.ok() && compiled.plan && cache_identity.ok()) {
        auto cached = std::make_shared<const compiler::ExecutionPlan>(*compiled.plan);
        std::lock_guard cache_lock(program_cache_mutex);
        const auto key = cache_identity.value().to_hex();
        std::erase_if(program_cache, [&](const auto& item) { return item.key == key; });
        program_cache.push_front({key, std::move(cached), compiled.diagnostics});
        while (program_cache.size() > 8U) program_cache.pop_back();
    }
    return compiled;
}

[[nodiscard]] Status RunPreparation::validate_edit(const blueprint::Graph& graph) const {
    auto inspection =
        std::make_shared<plugin::PackageInspectionSession>(config.performance.metadata_cache_bytes);
    auto inspected = inspect_compile_packages(graph, inspection);
    // Authoring must be able to preserve drafts that reference a package which
    // is not installed on this machine. Runtime preparation remains strict.
    if (!inspected.ok() && inspected.code() != ErrorCode::kFileNotFound &&
        inspected.code() != ErrorCode::kPluginNotFound) {
        return inspected;
    }
    auto catalog = build_compile_catalog(inspection);
    if (!catalog.ok()) return catalog.status();
    auto edit_types = catalog.value()->types;
    for (const auto& node : graph.nodes) {
        if (node.language.kind == blueprint::LanguageNodeKind::kNone) continue;
        const auto register_boundary_types = [&](const auto& pins) -> Status {
            for (const auto& pin : pins) {
                if (pin.kind != blueprint::PinKind::kData || pin.type_id.empty()) {
                    continue;
                }
                if (const auto* existing = edit_types.find_type(pin.type_id)) {
                    if (existing->schema_id != pin.schema_id ||
                        existing->contract_version != pin.contract_version) {
                        return app_status(
                            ErrorCode::kSchemaViolation,
                            "language boundary pin conflicts with the registered type contract",
                            "graph.nodes." + node.id + ".pins." + pin.id,
                            "Use the canonical schema and contract version for this type id.");
                    }
                    continue;
                }
                types::PinType declared;
                declared.id = pin.type_id;
                declared.schema_id = pin.schema_id;
                declared.contract_version = pin.contract_version;
                auto registered = edit_types.register_type(std::move(declared));
                if (!registered.ok()) {
                    const auto& diagnostic = registered.diagnostics.front();
                    return app_status(ErrorCode::kSchemaViolation, diagnostic.message,
                                      "graph.nodes." + node.id + ".pins." + pin.id,
                                      diagnostic.suggestion);
                }
            }
            return Status::Ok();
        };
        auto registered = register_boundary_types(node.inputs);
        if (!registered.ok()) return registered;
        registered = register_boundary_types(node.outputs);
        if (!registered.ok()) return registered;
    }
    auto edit_options = catalog.value()->options;
    const auto schema_known = [&](std::string_view schema_id) {
        return std::any_of(edit_options.payload_schemas.begin(), edit_options.payload_schemas.end(),
                           [&](const auto& schema) { return schema.schema_id == schema_id; });
    };
    for (const auto& node : graph.nodes) {
        const auto has_unknown_schema = [&](const auto& pins) {
            return std::any_of(pins.begin(), pins.end(), [&](const auto& pin) {
                return pin.kind == blueprint::PinKind::kData && !schema_known(pin.schema_id);
            });
        };
        if (has_unknown_schema(node.inputs) || has_unknown_schema(node.outputs)) {
            edit_options.enforce_payload_contracts = false;
            break;
        }
    }
    compiler::GraphCompiler compiler(std::move(edit_types));
    for (const auto& diagnostic : compiler.validate_edit(graph, edit_options)) {
        if (diagnostic.severity != diagnostics::Severity::kError &&
            diagnostic.severity != diagnostics::Severity::kFatal)
            continue;
        return Status::Error(ErrorCode::kSchemaViolation, diagnostic.message, "app.authoring",
                             diagnostic.node_id, diagnostic.pin_id, diagnostic.field_path,
                             diagnostic.suggestion);
    }
    return Status::Ok();
}

Result<std::vector<BlueprintNodeTemplate>> RunPreparation::list_templates() const {
    std::shared_lock store_read(*store_gate);
    return list_templates_locked();
}
}  // namespace openocean::app::engine
