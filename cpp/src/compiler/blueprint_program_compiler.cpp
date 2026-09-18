#include "openocean/compiler/blueprint_program_compiler.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "openocean/identity/execution_identity.hpp"

namespace openocean::compiler {
namespace {

struct AssetDiagnosticScope {
    ProgramCompileResult& result;
    std::string asset_id;
    std::size_t begin;
    ~AssetDiagnosticScope() {
        for (std::size_t index = begin; index < result.diagnostics.size(); ++index)
            if (result.diagnostics[index].asset_id.empty())
                result.diagnostics[index].asset_id = asset_id;
    }
};

void add_error(ProgramCompileResult& result, std::string code, std::string message,
               std::string node = {}) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.node_id = std::move(node);
    result.diagnostics.push_back(std::move(diagnostic));
}

bool has_errors(const ProgramCompileResult& result) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [](const auto& diagnostic) {
                           return diagnostic.severity == diagnostics::Severity::kError ||
                                  diagnostic.severity == diagnostics::Severity::kFatal;
                       });
}

std::size_t count_kind(const blueprint::Graph& graph, blueprint::LanguageNodeKind kind) {
    return static_cast<std::size_t>(
        std::count_if(graph.nodes.begin(), graph.nodes.end(),
                      [&](const auto& node) { return node.language.kind == kind; }));
}

}  // namespace

bool ProgramCompileResult::ok() const noexcept { return plan.has_value() && !has_errors(*this); }

ProgramCompileResult BlueprintProgramCompiler::compile(
    const project::BlueprintAsset& root, const project::AssetRegistry& registry,
    const ProjectAssetResolver& resolver, const CompileOptions& requested_options,
    const std::set<std::string>& external_call_targets) const {
    auto options = requested_options;
    if (!options.analysis_deadline)
        options.analysis_deadline =
            std::chrono::steady_clock::now() +
            std::chrono::milliseconds(std::min<std::uint64_t>(options.timeout_ms, 86400000));
    ProgramCompileResult result;
    const auto finalized = [&]() {
        for (auto& diagnostic : result.diagnostics)
            if (diagnostic.asset_id.empty()) diagnostic.asset_id = root.asset_id.value();
        return std::move(result);
    };
    std::size_t closure_nodes = 0, closure_edges = 0, closure_bytes = 0;
    std::set<std::string> charged_assets;
    const auto check_budget = [&]() {
        if (options.cancellation.is_cancelled() ||
            std::chrono::steady_clock::now() >= *options.analysis_deadline) {
            add_error(
                result, "OO-LANGUAGE-BUDGET",
                "Callable closure compilation cancelled or exceeded its preparation deadline");
            return false;
        }
        return true;
    };
    const auto charge_asset = [&](const project::BlueprintAsset& value) {
        if (!check_budget()) return false;
        if (charged_assets.contains(value.asset_id.value())) return true;
        const auto& graph = value.document.graph;
        auto charge = [](std::size_t& used, std::size_t incoming, std::size_t limit) {
            if (used > limit || incoming > limit - used) return false;
            used += incoming;
            return true;
        };
        bool fits = charge(closure_nodes, graph.nodes.size(), options.max_nodes) &&
                    charge(closure_edges, graph.edges.size(), options.max_edges);
        for (const auto& node : graph.nodes) {
            if (!fits) break;
            fits = charge(closure_bytes, 512, options.max_analysis_bytes) &&
                   charge(closure_bytes, node.id.size(), options.max_analysis_bytes);
            for (const auto& pin : node.inputs) {
                if (!fits) break;
                fits = charge(closure_bytes, 512, options.max_analysis_bytes) &&
                       charge(closure_bytes, pin.id.size(), options.max_analysis_bytes);
            }
            for (const auto& pin : node.outputs) {
                if (!fits) break;
                fits = charge(closure_bytes, 512, options.max_analysis_bytes) &&
                       charge(closure_bytes, pin.id.size(), options.max_analysis_bytes);
            }
        }
        for (const auto& edge : graph.edges) {
            if (!fits) break;
            fits = charge(closure_bytes, 512, options.max_analysis_bytes) &&
                   charge(closure_bytes, edge.id.size(), options.max_analysis_bytes);
        }
        if (!fits) {
            add_error(result, "OO-LANGUAGE-BUDGET",
                      "Callable closure exceeds aggregate node, edge or retained-index budget");
            result.diagnostics.back().asset_id = value.asset_id.value();
            return false;
        }
        charged_assets.insert(value.asset_id.value());
        return true;
    };
    if (!charge_asset(root)) return finalized();
    if (!resolver) {
        add_error(result, "OO-LANGUAGE-RESOLVER-001", "Project asset resolver is missing");
        return finalized();
    }
    const auto registry_status = registry.validate();
    if (!registry_status.ok()) {
        result.diagnostics.push_back(diagnostics::Diagnostic::from_status(registry_status));
        return finalized();
    }
    auto root_status = root.validate();
    if (!root_status.ok()) {
        result.diagnostics.push_back(diagnostics::Diagnostic::from_status(root_status));
        return finalized();
    }

    auto root_graph = graph_compiler_.compile(root.document, options);
    result.diagnostics.insert(result.diagnostics.end(), root_graph.diagnostics.begin(),
                              root_graph.diagnostics.end());
    if (!root_graph.ok() || !root_graph.plan) return finalized();
    auto plan = std::move(*root_graph.plan);
    plan.version = std::max(plan.version, std::uint32_t{3});
    plan.language.root_asset_id = root.asset_id.value();

    std::map<std::string, project::BlueprintAsset> loaded;
    std::set<std::string> visiting;
    std::set<std::string> complete;
    std::map<std::string, std::size_t> callable_depth;
    std::vector<std::string> path;
    auto contextualize = [&](diagnostics::Diagnostic& diagnostic) {
        std::string prefix = "assets";
        for (const auto& asset_id : path) prefix += "/" + asset_id;
        diagnostic.field_path =
            prefix + (diagnostic.field_path.empty() ? "" : "/" + diagnostic.field_path);
        if (diagnostic.suggestion.empty())
            diagnostic.suggestion =
                "Repair this asset and recompile the locked dependency closure.";
    };
    std::function<bool(const project::BlueprintAsset&)> visit;
    visit = [&](const project::BlueprintAsset& owner) {
        const auto owner_id = owner.asset_id.value();
        const AssetDiagnosticScope owner_diagnostics{result, owner_id, result.diagnostics.size()};
        struct PathScope {
            std::vector<std::string>& path;
            ~PathScope() { path.pop_back(); }
        };
        path.push_back(owner_id);
        const PathScope path_scope{path};
        if (path.size() > 64 || loaded.size() > 256) {
            add_error(result, "OO-LANGUAGE-LIMIT-001",
                      "Callable closure exceeds depth 64 or 256 assets");
            contextualize(result.diagnostics.back());
            return false;
        }
        if (complete.contains(owner_id)) {
            if (path.size() - 1 + callable_depth.at(owner_id) > 64) {
                add_error(result, "OO-LANGUAGE-LIMIT-001",
                          "Reused callable closure exceeds depth 64");
                contextualize(result.diagnostics.back());
                return false;
            }
            return true;
        }
        callable_depth[owner_id] = 1;
        if (!visiting.insert(owner_id).second) {
            add_error(result, "OO-LANGUAGE-RECURSION-001",
                      "Blueprint function recursion is forbidden");
            contextualize(result.diagnostics.back());
            return false;
        }
        for (const auto& node : owner.document.graph.nodes) {
            if (!check_budget()) return false;
            if (node.language.kind != blueprint::LanguageNodeKind::kCall &&
                node.language.kind != blueprint::LanguageNodeKind::kInterfaceCall)
                continue;
            std::string target = node.language.target_asset_id;
            if (node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall) {
                const auto binding = std::find_if(
                    root.language.interface_bindings.begin(),
                    root.language.interface_bindings.end(), [&](const auto& item) {
                        return item.interface_asset_id == node.language.interface_asset_id &&
                               item.method_id == node.language.method_id;
                    });
                if (binding == root.language.interface_bindings.end()) {
                    add_error(result, "OO-LANGUAGE-INTERFACE-001",
                              "Interface call has no explicit static binding", node.id);
                    visiting.erase(owner_id);
                    return false;
                }
                target = binding->implementation_asset_id;
                auto interface_id = project::AssetId::parse(node.language.interface_asset_id);
                if (!interface_id.ok()) {
                    add_error(result, "OO-LANGUAGE-INTERFACE-002", "Interface AssetId is malformed",
                              node.id);
                    visiting.erase(owner_id);
                    return false;
                }
                const auto* interface_entry = registry.find(interface_id.value());
                auto interface_asset = resolver(interface_id.value());
                if (interface_entry == nullptr || interface_entry->deleted ||
                    !interface_asset.ok() ||
                    interface_asset.value().asset_id != interface_id.value() ||
                    !interface_asset.value().validate().ok() ||
                    interface_asset.value().asset_type != "blueprint_interface" ||
                    interface_asset.value().document.content_digest !=
                        interface_entry->document_digest) {
                    add_error(result, "OO-LANGUAGE-INTERFACE-003",
                              "Interface asset is missing, stale, or has the wrong type", node.id);
                    visiting.erase(owner_id);
                    return false;
                }
                const auto method = std::find_if(
                    interface_asset.value().language.interface_methods.begin(),
                    interface_asset.value().language.interface_methods.end(),
                    [&](const auto& item) { return item.method_id == node.language.method_id; });
                if (method == interface_asset.value().language.interface_methods.end()) {
                    add_error(result, "OO-LANGUAGE-INTERFACE-004",
                              "Interface method is not declared", node.id);
                    visiting.erase(owner_id);
                    return false;
                }
                if (!charge_asset(interface_asset.value())) return false;
                loaded.emplace(interface_asset.value().asset_id.value(), interface_asset.value());
            }
            auto parsed = project::AssetId::parse(target);
            if (!parsed.ok() || visiting.contains(target)) {
                add_error(result, "OO-LANGUAGE-RECURSION-001",
                          "Blueprint function recursion is forbidden", node.id);
                contextualize(result.diagnostics.back());
                visiting.erase(owner_id);
                return false;
            }
            if (node.language.kind == blueprint::LanguageNodeKind::kCall &&
                external_call_targets.contains(target)) {
                plan.language.call_sites.push_back({node.id, target, {}, {}});
                if (owner.asset_id == root.asset_id) {
                    const auto root_node =
                        std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                     [&](const auto& item) { return item.node_id == node.id; });
                    if (root_node != plan.nodes.end()) {
                        root_node->language.target_asset_id = target;
                    }
                }
                continue;
            }
            const auto* entry = registry.find(parsed.value());
            if (entry == nullptr || entry->deleted) {
                add_error(result, "OO-LANGUAGE-ASSET-001", "Function call target is not registered",
                          node.id);
                visiting.erase(owner_id);
                return false;
            }
            const auto cached = loaded.find(target);
            auto resolved = cached == loaded.end()
                                ? resolver(parsed.value())
                                : Result<project::BlueprintAsset>::Ok(cached->second);
            if (!resolved.ok()) {
                result.diagnostics.push_back(
                    diagnostics::Diagnostic::from_status(resolved.status()));
                visiting.erase(owner_id);
                return false;
            }
            auto target_asset = std::move(resolved).value();
            if (!charge_asset(target_asset)) return false;
            if (target_asset.asset_id != parsed.value() || !target_asset.validate().ok() ||
                target_asset.asset_type != "function_blueprint" ||
                target_asset.document.content_digest != entry->document_digest) {
                add_error(
                    result, "OO-LANGUAGE-ASSET-002",
                    "Function asset identity, validity, type or digest does not match registry",
                    node.id);
                contextualize(result.diagnostics.back());
                visiting.erase(owner_id);
                return false;
            }
            if (owner.language.callable.kind == blueprint::CallableKind::kPureFunction &&
                target_asset.language.callable.kind != blueprint::CallableKind::kPureFunction) {
                add_error(result, "OO-LANGUAGE-PURITY-001",
                          "Pure function cannot call an effectful callable", node.id);
                visiting.erase(owner_id);
                return false;
            }
            if (node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall) {
                const auto interface_asset = loaded.find(node.language.interface_asset_id);
                const auto method = std::find_if(
                    interface_asset->second.language.interface_methods.begin(),
                    interface_asset->second.language.interface_methods.end(),
                    [&](const auto& item) { return item.method_id == node.language.method_id; });
                const bool event_kind = method->kind == blueprint::InterfaceMethodKind::kEvent;
                if (method->signature != target_asset.language.callable ||
                    (event_kind && target_asset.language.callable.kind !=
                                       blueprint::CallableKind::kEventHandler)) {
                    add_error(result, "OO-LANGUAGE-INTERFACE-005",
                              "Static implementation signature does not match interface method",
                              node.id);
                    visiting.erase(owner_id);
                    return false;
                }
            }
            plan.language.call_sites.push_back(
                {node.id, target, node.language.interface_asset_id, node.language.method_id});
            if (owner.asset_id == root.asset_id) {
                const auto root_node =
                    std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                 [&](const auto& item) { return item.node_id == node.id; });
                if (root_node != plan.nodes.end()) {
                    root_node->language.target_asset_id = target;
                }
            }
            loaded.emplace(target, target_asset);
            if (!visit(target_asset)) {
                visiting.erase(owner_id);
                return false;
            }
            callable_depth[owner_id] =
                std::max(callable_depth[owner_id], 1 + callable_depth.at(target));
        }
        visiting.erase(owner_id);
        complete.insert(owner_id);
        return true;
    };

    if (!visit(root)) return finalized();
    for (const auto& [asset_id, callable_asset] : loaded) {
        if (!check_budget()) return finalized();
        const AssetDiagnosticScope callable_diagnostics{result, asset_id,
                                                        result.diagnostics.size()};
        if (callable_asset.asset_type == "blueprint_interface") continue;
        const auto entry_count =
            count_kind(callable_asset.document.graph, callable_asset.language.callable.kind ==
                                                              blueprint::CallableKind::kEventHandler
                                                          ? blueprint::LanguageNodeKind::kEventEntry
                                                          : blueprint::LanguageNodeKind::kEntry);
        const auto return_count =
            count_kind(callable_asset.document.graph, blueprint::LanguageNodeKind::kReturn);
        if (entry_count != 1 || return_count != 1) {
            add_error(result, "OO-LANGUAGE-SHAPE-001",
                      "Function graph requires exactly one entry and one return");
            continue;
        }
        for (const auto& parameter : callable_asset.language.callable.parameters) {
            const bool input = parameter.direction == blueprint::FunctionParameterDirection::kInput;
            const auto endpoint = std::find_if(
                callable_asset.document.graph.nodes.begin(),
                callable_asset.document.graph.nodes.end(), [&](const auto& node) {
                    return input ? (node.language.kind == blueprint::LanguageNodeKind::kEntry ||
                                    node.language.kind == blueprint::LanguageNodeKind::kEventEntry)
                                 : node.language.kind == blueprint::LanguageNodeKind::kReturn;
                });
            if (endpoint == callable_asset.document.graph.nodes.end()) continue;
            const auto& pins = input ? endpoint->outputs : endpoint->inputs;
            const auto pin = std::find_if(pins.begin(), pins.end(), [&](const auto& item) {
                return item.id == parameter.id && item.kind == blueprint::PinKind::kData &&
                       item.schema_id == parameter.schema_id && item.type_id == parameter.type_id;
            });
            if (pin == pins.end()) {
                add_error(result, "OO-LANGUAGE-SIGNATURE-001",
                          "Callable parameter has no matching typed entry/return pin",
                          endpoint->id);
                result.diagnostics.back().pin_id = parameter.id;
                result.diagnostics.back().field_path =
                    "assets/" + asset_id + "/signature.parameters." + parameter.id;
            } else if (!input && parameter.required && !parameter.default_value.has_value() &&
                       std::none_of(callable_asset.document.graph.edges.begin(),
                                    callable_asset.document.graph.edges.end(),
                                    [&](const auto& edge) {
                                        return edge.kind == blueprint::EdgeKind::kData &&
                                               edge.to_node_id == endpoint->id &&
                                               edge.to_pin_id == parameter.id;
                                    })) {
                add_error(result, "OO-LANGUAGE-RETURN-001",
                          "Required callable output is not bound at Return", endpoint->id);
                result.diagnostics.back().pin_id = parameter.id;
                result.diagnostics.back().field_path =
                    "assets/" + asset_id + "/nodes." + endpoint->id;
            }
        }
        if (callable_asset.language.callable.kind == blueprint::CallableKind::kPureFunction &&
            (!callable_asset.language.state_cells.empty() ||
             callable_asset.document.graph.execution_model !=
                 blueprint::GraphExecutionModel::kDataflow ||
             std::any_of(callable_asset.document.graph.edges.begin(),
                         callable_asset.document.graph.edges.end(), [](const auto& edge) {
                             return edge.kind == blueprint::EdgeKind::kExec;
                         }) ||
             std::any_of(callable_asset.document.graph.nodes.begin(),
                         callable_asset.document.graph.nodes.end(), [](const auto& node) {
                             return (node.language.kind ==
                                         blueprint::LanguageNodeKind::kNone &&
                                     node.activation_mode !=
                                         blueprint::NodeActivationMode::kPureData) ||
                                    node.language.kind == blueprint::LanguageNodeKind::kStateRead ||
                                    node.language.kind ==
                                        blueprint::LanguageNodeKind::kStateWrite ||
                                    node.language.kind == blueprint::LanguageNodeKind::kEventEmit;
                         }))) {
            add_error(result, "OO-LANGUAGE-PURITY-002",
                      "Pure function cannot use exec flow, effectful nodes, explicit state, or events");
            continue;
        }
        auto compiled = graph_compiler_.compile(callable_asset.document, options);
        for (auto diagnostic : compiled.diagnostics) {
            diagnostic.field_path = "assets/" + asset_id + "/" + diagnostic.field_path;
            result.diagnostics.push_back(std::move(diagnostic));
        }
        if (!compiled.ok() || !compiled.plan) continue;
        for (auto& node : compiled.plan->nodes) {
            if (node.language.kind != blueprint::LanguageNodeKind::kInterfaceCall) continue;
            const auto binding = std::find_if(
                root.language.interface_bindings.begin(), root.language.interface_bindings.end(),
                [&](const auto& item) {
                    return item.interface_asset_id == node.language.interface_asset_id &&
                           item.method_id == node.language.method_id;
                });
            if (binding != root.language.interface_bindings.end()) {
                node.language.target_asset_id = binding->implementation_asset_id;
            }
        }
        CompiledCallable callable;
        callable.asset_id = asset_id;
        callable.asset_digest = callable_asset.document.content_digest;
        callable.signature = callable_asset.language.callable;
        callable.nodes = compiled.plan->nodes;
        callable.edges = compiled.plan->edges;
        callable.topological_order = compiled.plan->topological_order;
        callable.state_cells = callable_asset.language.state_cells;
        callable.execution_model = compiled.plan->execution_model;
        callable.control_flow = compiled.plan->control_flow;
        callable.node_payloads = callable_asset.document.node_payloads;
        plan.language.callables.push_back(std::move(callable));
    }
    for (const auto& binding : root.language.interface_bindings) {
        const auto found = loaded.find(binding.implementation_asset_id);
        if (found == loaded.end()) continue;
        plan.language.interface_bindings.push_back({binding.interface_asset_id, binding.method_id,
                                                    binding.implementation_asset_id,
                                                    found->second.document.content_digest});
    }
    if (has_errors(result)) return finalized();
    std::sort(plan.language.callables.begin(), plan.language.callables.end(),
              [](const auto& left, const auto& right) { return left.asset_id < right.asset_id; });
    auto digest = identity::fingerprint_language_program(plan.language);
    if (!digest.ok()) {
        add_error(result, "OO-LANGUAGE-IDENTITY", digest.status().message());
        return finalized();
    }
    plan.language.digest = digest.value().to_hex();
    result.plan = std::move(plan);
    return finalized();
}

}  // namespace openocean::compiler
