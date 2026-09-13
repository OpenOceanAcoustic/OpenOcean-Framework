#pragma once
/// @file value_serializer.hpp
/// @brief ValueSerializer — Value 序列化抽象策略（M01 设计模式：Strategy）。
///
/// 设计原则：
///   - 序列化策略与 Value 对象分离，支持 JSON / 二进制 / 自定义格式。
///   - JsonValueSerializer 为默认实现，支持完整的 round-trip。
///   - Serialization failure throws; deserialization returns Result.

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "value_policy.hpp"

#include <string>
#include <string_view>

namespace openocean {
namespace core {

// 前向声明
class Value;

/// @brief Value 序列化抽象策略。
///
/// 线程安全：实现类应保证 const 方法的线程安全性。
class ValueSerializer {
public:
    virtual ~ValueSerializer() = default;

    /// @brief 将 Value 序列化为字符串。
    [[nodiscard]] virtual std::string serialize(const Value& v) const = 0;

    /// @brief 从字符串反序列化为 Value。
    [[nodiscard]] virtual Result<Value> deserialize(std::string_view data) const = 0;

    /// @brief 返回序列化格式的内容类型标识（如 "application/json"）。
    [[nodiscard]] virtual std::string content_type() const noexcept = 0;
};

/// @brief JSON Value 序列化器。
///
/// Finite values round-trip with exact variant type, including empty typed arrays.
/// Scalar NaN serializes as null only under kNullOnSerialize; other nonfinite
/// scalars and all nonfinite array elements are rejected. Strict parsing rejects
/// malformed input, duplicate members, heterogeneous arrays, and numeric overflow.
class JsonValueSerializer final : public ValueSerializer {
public:
    /// @brief 使用默认策略构造。
    JsonValueSerializer() noexcept = default;

    /// @brief 使用自定义策略构造。
    explicit JsonValueSerializer(ValuePolicy policy) noexcept
        : policy_(std::move(policy)) {}

    [[nodiscard]] std::string serialize(const Value& v) const override;
    [[nodiscard]] Result<Value> deserialize(std::string_view data) const override;
    [[nodiscard]] std::string content_type() const noexcept override {
        return "application/json";
    }

private:
    ValuePolicy policy_;
};

}  // namespace core
}  // namespace openocean
