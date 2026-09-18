#pragma once
#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "project_types.hpp"
#include "run_resources.hpp"
#include "run_types.hpp"
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunPreparation;
class SessionService;
class ProjectService;
class GraphEditor;
class RunService;
class ObservationService;
class PluginService {
public:
    PluginService(const EngineConfig& config_input, std::mutex& mutex_input,
                  ProjectService& projects_input, RunService& execution_input)
        : config(config_input),
          mutex(mutex_input),
          projects(projects_input),
          execution(execution_input) {}
    Result<plugin::InstalledPluginPackage> install_plugin(const fs::path& apkg_root,
                                                          plugin::PluginInstallMode mode);
    Result<plugin::RemovedPluginPackage> uninstall_plugin(const std::string& plugin_id,
                                                          const std::string& plugin_version);
    Result<std::vector<plugin::PluginStoreEntry>> list_plugins() const;
    Result<plugin::ApkgPackage> inspect_plugin(const fs::path& apkg_root) const;
    Result<CompositePackageInspection> inspect_composite_package(
        const std::string& plugin_id, const std::string& plugin_version) const;
    Result<CompositeDependencyGraph> resolve_package_dependency_graph(
        const std::string& plugin_id, const std::string& plugin_version) const;
    Result<CompositeDerivationResult> derive_composite_to_project(DeriveCompositeRequest request);
    Result<CompositeBuildResult> build_composite_package(BuildCompositeRequest request);
    plugin::ApkgValidationReport validate_composite_package(
        const fs::path& package_path, plugin::ApkgValidationProfile profile) const;
    Result<plugin::ResolvedPluginRuntime> resolve_plugin_runtime(const std::string& plugin_id,
                                                                 const std::string& plugin_version);
    Result<InstalledSample> load_installed_sample(const std::string& plugin_id,
                                                  const std::string& plugin_version) const;

private:
    const EngineConfig& config;
    std::mutex& mutex;
    ProjectService& projects;
    RunService& execution;
};

}  // namespace openocean::app::engine
