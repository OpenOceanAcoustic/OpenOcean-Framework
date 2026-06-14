#pragma once
/// @file plugin_handle.hpp
/// @brief PluginHandle — 插件动态库句柄（骨架，M19 热更新安全点释放）。

#include <string>

namespace openocean {
namespace resource {

/// @brief 插件动态库句柄（骨架）。
///
/// Phase 1 MVP 仅定义类型；完整实现在 M19 Hot Reload 中完成。
class PluginHandle {
public:
    PluginHandle() = default;
    ~PluginHandle() = default;

    PluginHandle(PluginHandle&&) noexcept = default;
    PluginHandle& operator=(PluginHandle&&) noexcept = default;

    PluginHandle(const PluginHandle&) = delete;
    PluginHandle& operator=(const PluginHandle&) = delete;

    [[nodiscard]] const std::string& plugin_name() const noexcept { return name_; }
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }

private:
    std::string name_;
    bool loaded_ = false;
};

}  // namespace resource
}  // namespace openocean
