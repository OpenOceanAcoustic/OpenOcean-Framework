#pragma once
/// @file unit_registry.hpp
/// @brief UnitRegistry — 单位名称↔Unit 映射注册表（M01 设计模式：Registry）。
///
/// 设计原则：
///   - 异构查找：使用 transparent hash，string_view 查找零 std::string 分配。
///   - Thread safe: mutex-guarded operations and call_once singleton initialization.
///   - 预置 SI + 声学扩展单例，支持自定义单位注册。
///
/// @see core/unit/unit.hpp — Unit 不可变值对象

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include "openocean/base/result.hpp"
#include "unit.hpp"

namespace openocean {
namespace core {

/// @brief 单位名称↔Unit 映射注册表。
///
/// MVP 实现使用 std::mutex（后续可升级为 shared_mutex 以支持并发读）。
///
/// 使用方式：
/// @code
///   auto& reg = UnitRegistry::common();
///   auto result = reg.from_string("kHz");
///   if (result.ok()) { Unit u = result.value(); }
/// @endcode
class UnitRegistry {
public:
    UnitRegistry() = default;

    void register_unit(std::string_view name, Unit unit, std::string_view symbol = "");

    /// @brief 从名称查找单位。找不到返回 kInvalidArgument。
    [[nodiscard]] Result<Unit> from_string(std::string_view name) const noexcept;

    /// Returns an owned name snapshot, safe across concurrent registration.
    [[nodiscard]] std::string to_string(const Unit& unit) const;

    [[nodiscard]] static const UnitRegistry& si();
    [[nodiscard]] static const UnitRegistry& common();

private:
    struct TransparentHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        std::size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string>{}(s);
        }
    };

    struct UnitHash {
        std::size_t operator()(const Unit& u) const noexcept { return u.hash(); }
    };

    std::unordered_map<std::string, Unit, TransparentHash, std::equal_to<>> name_to_unit_;
    std::unordered_map<Unit, std::string, UnitHash> unit_to_name_;
    mutable std::mutex mutex_;
};

}  // namespace core
}  // namespace openocean
