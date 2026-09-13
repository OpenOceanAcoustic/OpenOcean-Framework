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
[[nodiscard]] Status RunPreparation::resolve_composite_nodes(blueprint::Graph& graph,
                                                 std::vector<PreparedComposite>& composites) const {
        for (auto& node : graph.nodes) {
            if (node.plugin_id.empty() || node.plugin_id == "openocean.builtin" ||
                node.plugin_id == "openocean.flow" || node.plugin_id == "openocean.language") {
                continue;
            }
            plugin::RuntimeResolveOptions options;
            options.plugin_store_root = config.plugin_store_root;
            options.plugin_id = node.plugin_id;
            options.plugin_version = node.plugin_version;
            auto kind = plugin::resolve_package_execution_kind(options);
            if (kind.is_error()) {
                if (kind.status().code() == ErrorCode::kFieldMissing) continue;
                return kind.status();
            }
            if (kind.value() != plugin::PackageExecutionKind::kBlueprintProgram) {
                continue;
            }
            auto resolved = plugin::resolve_composite_package(options);
            if (resolved.is_error()) return resolved.status();
            const auto declared_node =
                std::find_if(resolved.value().package_spec.nodes.begin(),
                             resolved.value().package_spec.nodes.end(),
                             [&](const plugin::PackageNodeContract& item) {
                                 return item.node_id == node.manifest_node_id;
                             });
            if (declared_node == resolved.value().package_spec.nodes.end()) {
                return app_status(ErrorCode::kPluginVersionMismatch,
                                  "composite graph node is not declared by the installed package",
                                  "graph.nodes[].manifest_node_id",
                                  "Reload the node from the installed package template.");
            }
            node.language.kind = blueprint::LanguageNodeKind::kCall;
            node.language.target_asset_id = resolved.value().root_asset.asset_id.value();
            composites.push_back(PreparedComposite{node.id, std::move(resolved).value()});
        }
        return Status::Ok();
    }

[[nodiscard]] Status RunPreparation::attach_composite_programs(
        compiler::ExecutionPlan& plan, const std::vector<PreparedComposite>& composites,
        const types::TypeRegistry& type_registry,
        const compiler::CompileOptions& compile_options) const {
        if (composites.empty()) return Status::Ok();
        hashing::HashBuilder digest;
        digest.update("openocean.language.composite.v1");
        digest.update(plan.language.digest);
        if (plan.language.root_asset_id.empty()) {
            plan.language.root_asset_id = plan.graph_id;
        }
        for (const auto& prepared : composites) {
            auto composite_program =
                plugin::compile_composite_program(prepared.package, type_registry, compile_options);
            if (composite_program.is_error()) return composite_program.status();
            for (const auto& callable : composite_program.value().callables) {
                const auto duplicate =
                    std::find_if(plan.language.callables.begin(), plan.language.callables.end(),
                                 [&](const compiler::CompiledCallable& existing) {
                                     return existing.asset_id == callable.asset_id;
                                 });
                if (duplicate != plan.language.callables.end()) {
                    if (duplicate->asset_digest != callable.asset_digest ||
                        duplicate->public_bindings != callable.public_bindings) {
                        return app_status(
                            ErrorCode::kPluginVersionMismatch,
                            "composite callable AssetId resolves to conflicting package facts",
                            "language.callables",
                            "Use unique immutable AssetIds or install matching package versions.");
                    }
                } else {
                    plan.language.callables.push_back(callable);
                }
            }
            // Definitions retain their owning asset scope when copied into the root program.
            // A child reused at two call sites is one definition with independent runtime frames.
            for (const auto& callable : composite_program.value().callables) {
                for (const auto& node : callable.nodes) {
                    if (node.language.kind != blueprint::LanguageNodeKind::kCall &&
                        node.language.kind != blueprint::LanguageNodeKind::kInterfaceCall)
                        continue;
                    const compiler::PlanCallSite site{
                        callable.asset_id + "::" + node.node_id, node.language.target_asset_id,
                        node.language.interface_asset_id, node.language.method_id};
                    const auto existing = std::find_if(
                        plan.language.call_sites.begin(), plan.language.call_sites.end(),
                        [&](const auto& value) { return value.node_id == site.node_id; });
                    if (existing != plan.language.call_sites.end() && *existing != site)
                        return app_status(ErrorCode::kPluginVersionMismatch,
                                          "scoped callable site has conflicting targets",
                                          "language.call_sites",
                                          "Rebuild the immutable dependency closure.");
                    if (existing == plan.language.call_sites.end())
                        plan.language.call_sites.push_back(site);
                }
            }
            for (const auto& site : composite_program.value().composite_call_sites) {
                const auto existing =
                    std::find_if(plan.language.composite_call_sites.begin(),
                                 plan.language.composite_call_sites.end(),
                                 [&](const auto& value) { return value.node_id == site.node_id; });
                if (existing != plan.language.composite_call_sites.end() && *existing != site)
                    return app_status(ErrorCode::kPluginVersionMismatch,
                                      "scoped composite site has conflicting dependency identities",
                                      "language.composite_call_sites",
                                      "Rebuild the immutable dependency closure.");
                if (existing == plan.language.composite_call_sites.end())
                    plan.language.composite_call_sites.push_back(site);
            }
            for (const auto& binding : composite_program.value().interface_bindings) {
                const auto duplicate = std::find(plan.language.interface_bindings.begin(),
                                                 plan.language.interface_bindings.end(), binding);
                if (duplicate == plan.language.interface_bindings.end()) {
                    plan.language.interface_bindings.push_back(binding);
                }
            }

            const auto& spec = *prepared.package.package_spec.execution.composite;
            hashing::HashBuilder lock_digest;
            lock_digest.update("openocean.plugin_dependency_lock.v1");
            std::vector<compiler::CompiledPackageDependency> dependencies;
            for (const auto& dependency : spec.dependencies) {
                lock_digest.update(dependency.plugin_id);
                lock_digest.update(dependency.version);
                lock_digest.update(dependency.package_digest);
                lock_digest.update(dependency.interface_hash);
                dependencies.push_back({dependency.plugin_id, dependency.version,
                                        dependency.package_digest, dependency.interface_hash});
            }
            std::sort(dependencies.begin(), dependencies.end(),
                      [](const auto& lhs, const auto& rhs) {
                          return std::tie(lhs.plugin_id, lhs.plugin_version, lhs.package_digest,
                                          lhs.interface_hash) <
                                 std::tie(rhs.plugin_id, rhs.plugin_version, rhs.package_digest,
                                          rhs.interface_hash);
                      });
            const auto lock_hex = lock_digest.finalize().to_hex();
            plan.language.call_sites.push_back({prepared.node_id, spec.root_asset_id, {}, {}});
            plan.language.composite_call_sites.push_back(
                {prepared.node_id, prepared.package.entry.plugin_id,
                 prepared.package.entry.plugin_version, prepared.package.entry.package_digest,
                 spec.root_asset_id, lock_hex, std::move(dependencies), spec.max_call_depth});
            digest.update(prepared.node_id);
            digest.update(prepared.package.entry.plugin_id);
            digest.update(prepared.package.entry.plugin_version);
            digest.update(prepared.package.entry.package_digest);
            digest.update(spec.root_asset_id);
            digest.update(spec.content_digest);
            digest.update(spec.execution_digest);
            digest.update(lock_hex);
        }
        std::sort(plan.language.callables.begin(), plan.language.callables.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.asset_id < rhs.asset_id; });
        std::sort(plan.language.call_sites.begin(), plan.language.call_sites.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.node_id < rhs.node_id; });
        std::sort(plan.language.composite_call_sites.begin(),
                  plan.language.composite_call_sites.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.node_id < rhs.node_id; });
        plan.language.digest = digest.finalize().to_hex();
        return Status::Ok();
    }


}  // namespace openocean::app::engine
