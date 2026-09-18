#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "openocean/project/asset_registry.hpp"

namespace openocean::project {

enum class ProjectOpenMode {
    kReadOnly,
    kReadWrite,
};

using AssetIdGenerator = std::function<Result<AssetId>()>;

struct ProjectCreateOptions {
    std::filesystem::path root;
    std::string name;
    AssetIdGenerator asset_id_generator;
};

class ProjectStore {
public:
    ~ProjectStore();
    ProjectStore(ProjectStore&&) noexcept;
    ProjectStore& operator=(ProjectStore&&) noexcept;
    ProjectStore(const ProjectStore&) = delete;
    ProjectStore& operator=(const ProjectStore&) = delete;

    [[nodiscard]] static Result<ProjectStore> create(const ProjectCreateOptions& options);
    [[nodiscard]] static Result<ProjectStore> open(const std::filesystem::path& root,
                                                   ProjectOpenMode mode);
    [[nodiscard]] static Result<BlueprintAsset> read_asset_file(const std::filesystem::path& path);

    [[nodiscard]] ProjectOpenMode mode() const noexcept;
    [[nodiscard]] const std::filesystem::path& root() const noexcept;
    [[nodiscard]] const BlueprintProjectManifest& manifest() const noexcept;
    [[nodiscard]] const AssetRegistry& registry() const noexcept;

    [[nodiscard]] Status write_asset(const BlueprintAsset& asset,
                                     const std::filesystem::path& relative_path);
    [[nodiscard]] Status rename_asset(const AssetId& asset_id,
                                      const std::filesystem::path& relative_path);
    [[nodiscard]] Status trash_asset(const AssetId& asset_id);
    [[nodiscard]] Status restore_asset(const AssetId& asset_id);
    [[nodiscard]] Result<BlueprintAsset> load_asset(const AssetId& asset_id) const;
    [[nodiscard]] Status rebuild_registry();
    [[nodiscard]] Status enable_checkpoint_storage();

private:
    friend class ProjectWorkspace;
    [[nodiscard]] static Result<ProjectStore> open_for_workspace(const std::filesystem::path& root,
                                                                 ProjectOpenMode mode,
                                                                 bool validate_assets);
    struct Impl;
    explicit ProjectStore(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

}  // namespace openocean::project
