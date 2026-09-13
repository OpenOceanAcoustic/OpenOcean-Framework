#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/project/models.hpp"
#include "openocean/python/python_worker.hpp"

namespace openocean::plugin {

struct PluginStoreEntry {
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string package_digest;
    std::filesystem::path install_root;
    std::uint64_t generation = 1;
};

struct RuntimeResolveOptions {
    std::filesystem::path plugin_store_root;
    std::string plugin_id;
    std::string plugin_version;
    std::filesystem::path process_root;
    artifact::SharedArtifactStore* shared_artifacts = nullptr;
    std::unordered_map<std::string, std::string> environment;
    // Host-approved roots only; package metadata cannot grant filesystem access.
    std::vector<std::filesystem::path> allowed_artifact_roots{};
};

struct ResolvedPluginRuntime {
    PluginStoreEntry entry;
    ApkgPackage package;
    process::ProtocolWorkerRuntimeSpec spec;
};

struct ResolvedCommandRuntime {
    PluginStoreEntry entry;
    ApkgPackage package;
    std::string manifest_node_id;
    command::CommandSpec spec;
};

struct ResolvedPythonRuntime {
    PluginStoreEntry entry;
    ApkgPackage package;
    std::string manifest_node_id;
    python::PythonWorkerSpec spec;
};

struct ResolvedCompositePackage {
    std::filesystem::path plugin_store_root;
    PluginStoreEntry entry;
    ApkgPackage package;
    PluginPackageSpec package_spec;
    project::BlueprintAsset root_asset;
    std::vector<project::BlueprintAsset> assets;
    std::vector<PluginStoreEntry> dependencies;
};

[[nodiscard]] Result<PackageExecutionKind> resolve_package_execution_kind(
    const RuntimeResolveOptions& options);

[[nodiscard]] Result<ResolvedCommandRuntime> resolve_command_runtime(
    const RuntimeResolveOptions& options, const std::string& manifest_node_id = {});

[[nodiscard]] Result<ResolvedPythonRuntime> resolve_python_worker_runtime(
    const RuntimeResolveOptions& options, const std::string& manifest_node_id);
[[nodiscard]] Status patch_graph_node_for_python_runtime(blueprint::Graph& graph,
                                                         const ResolvedPythonRuntime& resolved,
                                                         const std::string& node_id);
[[nodiscard]] Status patch_plan_node_for_python_runtime(compiler::PlanNode& node,
                                                        const ResolvedPythonRuntime& resolved);

[[nodiscard]] Result<ResolvedCompositePackage> resolve_composite_package(
    const RuntimeResolveOptions& options);

[[nodiscard]] Result<compiler::CompiledCallable> compile_composite_callable(
    const ResolvedCompositePackage& resolved, const types::TypeRegistry& type_registry = {},
    const compiler::CompileOptions& options = {});

[[nodiscard]] Result<compiler::LanguageProgram> compile_composite_program(
    const ResolvedCompositePackage& resolved, const types::TypeRegistry& type_registry = {},
    const compiler::CompileOptions& options = {});

[[nodiscard]] Result<std::vector<PluginStoreEntry>> list_installed_plugins(
    const std::filesystem::path& plugin_store_root);

[[nodiscard]] Result<PluginStoreEntry> find_installed_plugin(
    const std::filesystem::path& plugin_store_root, const std::string& plugin_id,
    const std::string& plugin_version = {});

[[nodiscard]] Result<ResolvedPluginRuntime> resolve_process_worker_runtime(
    const RuntimeResolveOptions& options, const std::string& manifest_node_id = {});

[[nodiscard]] Result<blueprint::Graph> load_installed_sample_graph(
    const std::filesystem::path& plugin_store_root, const std::string& plugin_id,
    const std::string& plugin_version = {});

[[nodiscard]] Result<runtime::RunContext::DataPayload> load_installed_sample_payload(
    const std::filesystem::path& plugin_store_root, const std::string& plugin_id,
    const std::string& plugin_version = {});

[[nodiscard]] Status patch_graph_node_for_runtime(
    blueprint::Graph& graph, const PluginManifest& manifest,
    const process::ProtocolWorkerRuntimeSpec& spec,
    const std::string& fallback_node_id = "sample_node");

[[nodiscard]] Status patch_graph_node_for_command_runtime(
    blueprint::Graph& graph, const PluginManifest& manifest, const ResolvedCommandRuntime& resolved,
    const std::string& fallback_node_id = "sample_node");

[[nodiscard]] Status patch_plan_node_for_runtime(compiler::PlanNode& node,
                                                 const PluginManifest& manifest,
                                                 const process::ProtocolWorkerRuntimeSpec& spec);

[[nodiscard]] Status patch_plan_node_for_command_runtime(compiler::PlanNode& node,
                                                         const PluginManifest& manifest,
                                                         const ResolvedCommandRuntime& resolved);

[[nodiscard]] compiler::CompileOptions relaxed_runtime_compile_options(
    std::string plan_id_prefix = "runtime");

}  // namespace openocean::plugin
