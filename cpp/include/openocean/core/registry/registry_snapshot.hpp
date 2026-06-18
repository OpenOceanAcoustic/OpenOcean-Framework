#pragma once
/// @file registry_snapshot.hpp
/// @brief PluginOverlay + RegistrySnapshot — 三层架构 Layer 2+3（M01 Registry 重构）。
///
/// 审计修复（2026-06-18）：
///   - P0: PluginOverlay 使用 std::call_once 线程安全初始化。
///   - P1: register_entry 返回 Result<void>，冲突拒绝（非静默覆盖）。
///   - P1: RegistrySnapshot::freeze() 冻结为不可变只读副本，to_string 安全。
///   - P1: all_names() 返回稳定顺序列表。

#include "builtin_registry.hpp"
#include "openocean/base/result.hpp"

#include <memory>
#include <mutex>
#include <shared_mutex>
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openocean {
namespace core {

// =============================================================================
// PluginOverlay — 线程安全扩展层
// =============================================================================

/// @brief 插件扩展注册表（线程安全，冲突拒绝）。
///
/// 使用方式：
/// @code
///   PluginOverlay overlay;
///   auto r = overlay.register_entry({"custom_cap", 100, "自定义能力", "Custom"});
///   REQUIRE(r.ok()); // 首次注册成功
///   auto r2 = overlay.register_entry({"custom_cap", 200, "重复", "Custom"});
///   REQUIRE(r2.is_error()); // 冲突拒绝
/// @endcode
class PluginOverlay {
public:
    PluginOverlay() = default;

    /// @brief 注册条目。同名冲突返回 kAlreadyExists。
    [[nodiscard]] Status register_entry(RegistryEntry entry);

    /// @brief 强制覆盖已有条目（需显式意图）。
    void register_or_replace(RegistryEntry entry);

    /// @brief 线程安全查找。
    [[nodiscard]] const RegistryEntry* find(std::string_view name) const noexcept;

    /// @brief 与 BuiltinRegistry 合并冻结为快照。
    [[nodiscard]] std::vector<RegistryEntry> snapshot(const BuiltinRegistry& builtin) const;

    /// @brief 条目数量。
    [[nodiscard]] std::size_t size() const noexcept;

private:
    struct TransparentHash { using is_transparent = void;
        std::size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
        std::size_t operator()(const std::string& s)  const noexcept { return std::hash<std::string>{}(s); } };
    std::unordered_map<std::string, RegistryEntry, TransparentHash, std::equal_to<>> entries_;
    mutable std::shared_mutex mutex_;
};

// =============================================================================
// RegistrySnapshot — 冻结不可变快照
// =============================================================================

/// @brief 注册表冻结快照（不可变，零锁读取，供 Compiler 使用）。
///
/// 使用方式：
/// @code
///   auto snapshot = RegistrySnapshot::freeze(
///       BuiltinRegistry::capabilities(), overlay);
///   auto* entry = snapshot.find("arrivals"); // 零锁
/// @endcode
class RegistrySnapshot {
public:
    RegistrySnapshot() = default;

    /// @brief 合并 Builtin + PluginOverlay，冻结为不可变快照。
    [[nodiscard]] static RegistrySnapshot freeze(
        const BuiltinRegistry& builtin,
        const PluginOverlay& overlay);

    [[nodiscard]] const RegistryEntry* find(std::string_view name) const noexcept;
    [[nodiscard]] const RegistryEntry* find_by_id(std::uint32_t id) const noexcept;
    [[nodiscard]] std::vector<std::string_view> all_names() const noexcept;  // stable order
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] std::uint32_t version() const noexcept { return version_; }

    bool operator==(const RegistrySnapshot& rhs) const noexcept;
    bool operator!=(const RegistrySnapshot& rhs) const noexcept { return !(*this == rhs); }

private:
    std::vector<RegistryEntry> entries_;
    std::uint32_t version_ = 0;
    std::unordered_map<std::string_view, std::size_t> name_index_;
};

}  // namespace core
}  // namespace openocean
