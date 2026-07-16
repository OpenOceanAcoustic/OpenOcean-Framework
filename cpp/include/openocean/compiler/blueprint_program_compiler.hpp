#pragma once

#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/project/asset_registry.hpp"

#include <functional>
#include <optional>
#include <set>
#include <utility>

namespace openocean::compiler {

using ProjectAssetResolver = std::function<Result<project::BlueprintAsset>(
    const project::AssetId&)>;

struct ProgramCompileResult {
    std::optional<ExecutionPlan> plan;
    std::vector<diagnostics::Diagnostic> diagnostics;
    [[nodiscard]] bool ok() const noexcept;
};

class BlueprintProgramCompiler {
public:
    BlueprintProgramCompiler() = default;
    explicit BlueprintProgramCompiler(types::TypeRegistry registry)
        : graph_compiler_(std::move(registry)) {}
    [[nodiscard]] ProgramCompileResult compile(
        const project::BlueprintAsset& root,
        const project::AssetRegistry& registry,
        const ProjectAssetResolver& resolver,
        const CompileOptions& options = {},
        const std::set<std::string>& external_call_targets = {}) const;
private:
    GraphCompiler graph_compiler_;
};

}  // namespace openocean::compiler
