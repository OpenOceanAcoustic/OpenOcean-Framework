#pragma once
/// @file tensor.hpp
/// @brief Tensor — N 维数组 + 元数据（M01，Bridge 模式）。
///
/// 设计原则：
///   - TensorBase ABC：维度无关接口，支持多态视图（TensorView）。
///   - TensorStorage：64 字节对齐的连续内存管理（RAII + MoveOnly）。
///   - TensorPolicy：行/列主序、边界检查、对齐控制。
///
/// 设计模式：Bridge (TensorBase+TensorStorage) + Strategy (TensorPolicy)

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/core/unit/unit.hpp"

namespace openocean {
namespace core {

enum class TensorDType : std::uint8_t { kFloat64 = 0, kInt64 = 1 };

// Metadata only: this descriptor never contains or restores sample values.
struct TensorDescriptor {
    std::vector<std::size_t> shape{};
    TensorDType dtype = TensorDType::kFloat64;
    Unit unit{};
    std::string coordinate_frame{};
    std::size_t element_count = 0;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<TensorDescriptor> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<TensorDescriptor> parse_json(std::string_view bytes);
};

/// @brief Tensor 行为策略（遵循 M00 Policy Struct 模式）。
struct TensorPolicy {
    enum class MemoryLayout : std::uint8_t { kRowMajor = 0, kColumnMajor = 1 };
    enum class BoundsCheck : std::uint8_t { kStrict = 0, kRelease = 1 };
    MemoryLayout layout = MemoryLayout::kRowMajor;
    BoundsCheck bounds = BoundsCheck::kStrict;
    std::size_t alignment = 64;
};

/// @brief N 维数组 + 元数据（P1 修复：对齐分配）。
class Tensor {
public:
    Tensor() noexcept = default;

    Tensor(std::vector<std::size_t> shape, TensorDType dtype, Unit unit = Unit::dimensionless(),
           std::string coordinate_frame = "", TensorPolicy policy = TensorPolicy{});

    // ---- 元数据 ----
    [[nodiscard]] const std::vector<std::size_t>& shape() const noexcept { return shape_; }
    [[nodiscard]] std::size_t ndim() const noexcept { return shape_.size(); }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] TensorDType dtype() const noexcept { return dtype_; }
    [[nodiscard]] const Unit& unit() const noexcept { return unit_; }
    [[nodiscard]] const std::string& coordinate_frame() const noexcept { return coord_frame_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    // ---- 数据访问 ----
    [[nodiscard]] double* float64_data() noexcept;
    [[nodiscard]] const double* float64_data() const noexcept;
    [[nodiscard]] std::int64_t* int64_data() noexcept;
    [[nodiscard]] const std::int64_t* int64_data() const noexcept;

    // ---- 索引（行主序） ----
    [[nodiscard]] std::size_t index_to_offset(
        const std::vector<std::size_t>& indices) const noexcept;

    // ---- 拷贝 ----
    bool copy_from(std::span<const double> src) noexcept;
    bool copy_from(std::span<const std::int64_t> src) noexcept;

    // ---- 比较 ----
    [[nodiscard]] bool operator==(const Tensor& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Tensor& rhs) const noexcept { return !(*this == rhs); }

    // ---- 序列化（P0 修复：完整 round-trip） ----
    [[nodiscard]] TensorDescriptor descriptor() const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<Tensor> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<Tensor> parse_json(std::string_view bytes);
    // Compatibility metadata importer. Allocates zeroed storage, never restores data.
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Tensor from_json(std::string_view json);

private:
    static void* aligned_alloc(std::size_t size, std::size_t alignment);
    static void aligned_free(void* ptr) noexcept;

    std::vector<std::size_t> shape_;
    std::size_t size_ = 0;
    TensorDType dtype_ = TensorDType::kFloat64;
    Unit unit_;
    std::string coord_frame_;
    TensorPolicy policy_;
    std::unique_ptr<std::uint8_t[], decltype(&aligned_free)> data_{nullptr, aligned_free};
};

}  // namespace core
}  // namespace openocean
