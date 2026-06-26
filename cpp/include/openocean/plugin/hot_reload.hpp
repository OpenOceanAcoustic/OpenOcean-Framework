#pragma once
/// @file hot_reload.hpp
/// @brief M19 restart-safe plugin generation manager.

#include "openocean/base/result.hpp"
#include "openocean/plugin/manifest.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace plugin {

enum class ReloadPolicy : std::uint8_t {
    kRestartSafe = 0,
};

[[nodiscard]] std::string_view to_string(ReloadPolicy policy) noexcept;

struct PluginGeneration {
    std::uint64_t generation = 0;
    std::vector<PluginManifest> manifests;

    [[nodiscard]] const PluginManifest* find_manifest(std::string_view plugin_id,
                                                       std::string_view version = {}) const noexcept;
};

struct ReloadEvent {
    std::uint64_t previous_generation = 0;
    std::uint64_t new_generation = 0;
    std::string plugin_id;
    std::string plugin_version;
    std::string status;
    std::string message;
};

class HotReloadManager {
public:
    HotReloadManager();

    [[nodiscard]] std::shared_ptr<const PluginGeneration> acquire_generation() const noexcept;
    [[nodiscard]] std::uint64_t current_generation() const noexcept;
    [[nodiscard]] std::vector<ReloadEvent> events() const;

    [[nodiscard]] Result<std::uint64_t> install_generation(std::vector<PluginManifest> manifests,
                                                           ReloadPolicy policy = ReloadPolicy::kRestartSafe);

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const PluginGeneration> current_;
    std::vector<ReloadEvent> events_;
};

}  // namespace plugin
}  // namespace openocean
