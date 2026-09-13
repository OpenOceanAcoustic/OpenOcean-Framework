#pragma once

#include "openocean/app/openocean_engine.hpp"

namespace openocean::app::detail {

class CompositePackageService {
public:
    explicit CompositePackageService(const EngineConfig& config) : config_(config) {}

    [[nodiscard]] Result<CompositePackageInspection> inspect(
        const std::string& plugin_id, const std::string& plugin_version) const;
    [[nodiscard]] Result<CompositeDependencyGraph> dependency_graph(
        const std::string& plugin_id, const std::string& plugin_version) const;
    [[nodiscard]] Result<CompositeDerivationResult> derive(project::ProjectWorkspace& workspace,
                                                           DeriveCompositeRequest request) const;
    [[nodiscard]] Result<CompositeBuildResult> build(project::ProjectWorkspace& workspace,
                                                     BuildCompositeRequest request) const;
    [[nodiscard]] plugin::ApkgValidationReport validate(
        const std::filesystem::path& package_path, plugin::ApkgValidationProfile profile) const;

private:
    const EngineConfig& config_;
};

}  // namespace openocean::app::detail
