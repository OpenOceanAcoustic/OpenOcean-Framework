#pragma once
/// @file parameter_set.hpp
/// @brief ParameterSet — 异构键值参数集（M01，Builder + 透明哈希设计）。
///
/// 设计原则：
///   - 透明哈希（is_transparent）：get(string_view) 零 std::string 分配。
///   - ParameterPolicy 控制键校验/覆盖/缺失行为。
///   - ParameterSetBuilder 提供流式构建。
///
/// 设计模式：Builder + Strategy (Policy) + Registry (异构查找)

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/core/field_path.hpp"
#include "openocean/core/value/value.hpp"

namespace openocean {
namespace core {

/// @brief 参数集行为策略。
struct ParameterPolicy {
    bool keys_are_case_sensitive = true;
    bool allow_overwrite = true;
    bool validate_key_format = false;
};

/// @brief 键值参数集（透明哈希，零分配查找）。
///
/// 使用方式：
/// @code
///   ParameterSet ps;
///   ps.set("frequency", Value::from_float64(15000.0));
///   std::string_view key = "frequency";
///   auto* v = ps.get(key);  // 零分配：string_view 查找
/// @endcode
class ParameterSet {
public:
    ParameterSet() = default;

    // ---- 写入 ----
    void set(const std::string& key, Value value);
    void set_parameter_set(const std::string& key, const std::shared_ptr<ParameterSet>& ps);

    // ---- 读取（异构查找） ----
    [[nodiscard]] const Value* get(std::string_view key) const noexcept;
    [[nodiscard]] Value get_or(std::string_view key, Value default_value) const;
    /// Legacy dot-key adapter. Returned pointer belongs to this tree and remains
    /// valid until its owning entry is erased or replaced. Strings are never decoded.
    [[nodiscard]] const Value* get_path(const std::string& dot_path) const;

    [[nodiscard]] const ParameterSet* get_parameter_set(std::string_view key) const noexcept;
    [[nodiscard]] Result<nlohmann::json> read(const FieldPath& path) const;
    [[nodiscard]] Result<Value> get_value(const FieldPath& path) const;
    [[nodiscard]] Status assign(const FieldPath& path, nlohmann::json value,
                                bool create_missing = false);
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<ParameterSet> from_json_object(const nlohmann::json& value);
    // Explicit import only for pre-tree JSON-string-encoded nested ParameterSets.
    [[nodiscard]] static Result<ParameterSet> parse_legacy_nested_json(std::string_view bytes);

    // ---- 查询 ----
    [[nodiscard]] bool contains(std::string_view key) const noexcept;
    [[nodiscard]] std::vector<std::string> keys() const;
    [[nodiscard]] std::size_t size() const noexcept { return params_.size() + nested_.size(); }
    [[nodiscard]] bool empty() const noexcept { return params_.empty() && nested_.empty(); }

    bool erase(const std::string& key) noexcept;
    void clear() noexcept;

    [[nodiscard]] bool operator==(const ParameterSet& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ParameterSet& rhs) const noexcept {
        return !(*this == rhs);
    }

    [[nodiscard]] std::string to_json() const;
    /// Strict whole-object parse; rejects malformed/unsupported values and duplicate keys.
    [[nodiscard]] static Result<ParameterSet> parse_json(std::string_view json);
    /// Throws std::invalid_argument on parse failure.
    [[nodiscard]] static ParameterSet from_json(std::string_view json);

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
    std::unordered_map<std::string, Value, TransparentHash, std::equal_to<>> params_;
    std::unordered_map<std::string, ParameterSet, TransparentHash, std::equal_to<>> nested_;
};

}  // namespace core
}  // namespace openocean
