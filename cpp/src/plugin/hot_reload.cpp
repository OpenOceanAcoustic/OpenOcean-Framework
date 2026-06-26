#include "openocean/plugin/hot_reload.hpp"

#include <algorithm>
#include <utility>

namespace openocean {
namespace plugin {

namespace {

[[nodiscard]] Status reload_error(ErrorCode code,
                                  std::string message,
                                  std::string field_path,
                                  std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "plugin.hot_reload",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

}  // namespace

std::string_view to_string(ReloadPolicy policy) noexcept {
    switch (policy) {
        case ReloadPolicy::kRestartSafe: return "restart_safe";
    }
    return "restart_safe";
}

const PluginManifest* PluginGeneration::find_manifest(std::string_view plugin_id,
                                                       std::string_view version) const noexcept {
    const auto it = std::find_if(manifests.begin(), manifests.end(), [&](const PluginManifest& manifest) {
        if (manifest.plugin_id != plugin_id) return false;
        return version.empty() || manifest.version == version;
    });
    return it == manifests.end() ? nullptr : &(*it);
}

HotReloadManager::HotReloadManager() {
    auto generation = std::make_shared<PluginGeneration>();
    generation->generation = 0;
    current_ = std::move(generation);
}

std::shared_ptr<const PluginGeneration> HotReloadManager::acquire_generation() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_;
}

std::uint64_t HotReloadManager::current_generation() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_ == nullptr ? 0 : current_->generation;
}

std::vector<ReloadEvent> HotReloadManager::events() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_;
}

Result<std::uint64_t> HotReloadManager::install_generation(std::vector<PluginManifest> manifests,
                                                           ReloadPolicy policy) {
    if (policy != ReloadPolicy::kRestartSafe) {
        return Result<std::uint64_t>::Error(reload_error(
            ErrorCode::kInvalidArgument,
            "unsupported hot reload policy",
            "reload_policy",
            "M19 only supports restart-safe generation swaps."));
    }
    if (manifests.empty()) {
        return Result<std::uint64_t>::Error(reload_error(
            ErrorCode::kInvalidArgument,
            "plugin generation must contain at least one manifest",
            "manifests",
            "Install a non-empty validated manifest set."));
    }

    PluginManifestRegistry registry;
    for (const auto& manifest : manifests) {
        auto validation = registry.register_manifest(manifest);
        if (!validation.ok()) {
            return Result<std::uint64_t>::Error(reload_error(
                ErrorCode::kPluginError,
                "plugin generation contains invalid or duplicate manifests",
                "manifests." + manifest.plugin_id,
                "Validate and de-duplicate plugin_id + version before reload."));
        }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const auto previous = current_ == nullptr ? 0 : current_->generation;
    auto next = std::make_shared<PluginGeneration>();
    next->generation = previous + 1;
    next->manifests = std::move(manifests);
    for (const auto& manifest : next->manifests) {
        events_.push_back(ReloadEvent{
            .previous_generation = previous,
            .new_generation = next->generation,
            .plugin_id = manifest.plugin_id,
            .plugin_version = manifest.version,
            .status = "installed",
            .message = "restart-safe plugin generation installed",
        });
    }
    current_ = std::move(next);
    return Result<std::uint64_t>::Ok(current_->generation);
}

}  // namespace plugin
}  // namespace openocean
