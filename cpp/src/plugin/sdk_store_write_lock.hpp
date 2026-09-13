#pragma once

#include <cstdint>
#include <filesystem>

#include "openocean/base/result.hpp"

namespace openocean::plugin::sdk_detail {

// A live OS lock, not the existence of its persistent lock file, owns write access.
// Inspection stays lock-free. Internal rollback receives the current guard instead
// of recursively acquiring a second lock on the same store.
class PluginStoreWriteGuard {
public:
    [[nodiscard]] static Result<PluginStoreWriteGuard> acquire(const std::filesystem::path& root);
    ~PluginStoreWriteGuard();
    PluginStoreWriteGuard(const PluginStoreWriteGuard&) = delete;
    PluginStoreWriteGuard& operator=(const PluginStoreWriteGuard&) = delete;
    PluginStoreWriteGuard(PluginStoreWriteGuard&& other) noexcept;
    PluginStoreWriteGuard& operator=(PluginStoreWriteGuard&& other) noexcept;
    [[nodiscard]] const std::filesystem::path& store_root() const noexcept { return root_; }

private:
    PluginStoreWriteGuard(std::intptr_t native, std::filesystem::path root) noexcept;
    void release() noexcept;
    std::intptr_t native_ = -1;
    bool locked_ = false;
    std::filesystem::path root_;
};

}  // namespace openocean::plugin::sdk_detail
