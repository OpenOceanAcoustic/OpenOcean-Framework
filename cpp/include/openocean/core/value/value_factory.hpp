#pragma once
/// @file value_factory.hpp
/// @brief ValueFactory — Value 对象创建工厂（M01 设计模式：Factory + Strategy）。
///
/// 设计原则：
///   - 抽象工厂接口：允许不同的 Value 创建策略（严格/宽松/调试模式）。
///   - DefaultValueFactory 应用 ValuePolicy 进行类型校验和 NaN/溢出处理。
///   - 所有工厂方法返回 Result<Value>（M00 错误模型），非静默返回 kNull。
///
/// @see core/value/value.hpp — Value 类型安全变体
/// @see core/value/value_policy.hpp — ValuePolicy 行为策略

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "value_policy.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace core {

// 前向声明
class Value;

/// @brief Value 对象创建抽象工厂。
///
/// 线程安全：实现类应保证 const 方法的线程安全性。
/// 工厂实例通常为单线程使用（注入到 DAGExecutor / NodeContext）。
class ValueFactory {
public:
    virtual ~ValueFactory() = default;

    /// @brief 创建空值。
    [[nodiscard]] virtual Value create_null() const noexcept = 0;

    /// @brief 创建布尔值。
    [[nodiscard]] virtual Value create_bool(bool v) const noexcept = 0;

    /// @brief 创建 64 位整数。
    [[nodiscard]] virtual Value create_int64(std::int64_t v) const noexcept = 0;

    /// @brief 创建双精度浮点。根据 ValuePolicy::NaNBehavior 处理 NaN。
    [[nodiscard]] virtual Result<Value> create_float64(double v) const noexcept = 0;

    /// @brief 创建字符串。
    [[nodiscard]] virtual Value create_string(std::string v) const noexcept = 0;

    /// @brief 创建双精度浮点数组（从 span 零拷贝或复制）。
    [[nodiscard]] virtual Value create_float64_array(std::span<const double> v) const = 0;

    /// @brief 创建 64 位整数数组。
    [[nodiscard]] virtual Value create_int64_array(std::span<const std::int64_t> v) const = 0;

    /// @brief 创建字符串数组。
    [[nodiscard]] virtual Value create_string_array(std::vector<std::string> v) const = 0;

    /// @brief 从 JSON 字符串创建 Value。
    [[nodiscard]] virtual Result<Value> from_json(std::string_view json) const noexcept = 0;

    /// @brief 获取当前策略（只读）。
    [[nodiscard]] virtual const ValuePolicy& policy() const noexcept = 0;
};

/// @brief 默认 Value 工厂实现。
///
/// 在创建时应用 ValuePolicy：
///   - NaN 值根据 NaNBehavior 处理。
///   - 类型强制根据 CoercionMode 处理。
///   - 小型数组根据 array_sso_threshold 选择内联/堆存储。
class DefaultValueFactory final : public ValueFactory {
public:
    /// @brief 使用默认策略构造。
    DefaultValueFactory() noexcept = default;

    /// @brief 使用自定义策略构造。
    explicit DefaultValueFactory(ValuePolicy policy) noexcept
        : policy_(std::move(policy)) {}

    // ---- ValueFactory 接口实现 ----
    [[nodiscard]] Value create_null() const noexcept override;
    [[nodiscard]] Value create_bool(bool v) const noexcept override;
    [[nodiscard]] Value create_int64(std::int64_t v) const noexcept override;
    [[nodiscard]] Result<Value> create_float64(double v) const noexcept override;
    [[nodiscard]] Value create_string(std::string v) const noexcept override;
    [[nodiscard]] Value create_float64_array(std::span<const double> v) const override;
    [[nodiscard]] Value create_int64_array(std::span<const std::int64_t> v) const override;
    [[nodiscard]] Value create_string_array(std::vector<std::string> v) const override;
    [[nodiscard]] Result<Value> from_json(std::string_view json) const noexcept override;
    [[nodiscard]] const ValuePolicy& policy() const noexcept override { return policy_; }

private:
    ValuePolicy policy_;
};

}  // namespace core
}  // namespace openocean
