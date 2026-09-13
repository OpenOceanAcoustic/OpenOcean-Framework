/// @file tensor.cpp — Tensor 实现（M01，P0 round-trip + P1 对齐修复）。
#include "openocean/core/tensor/tensor.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <malloc.h>
#else
#include <cstdlib>
#endif

namespace openocean {
namespace core {

void* Tensor::aligned_alloc(std::size_t size, std::size_t alignment) {
    if (alignment < alignof(void*) || (alignment & (alignment - 1U)) != 0)
        throw std::invalid_argument(
            "Tensor alignment must be a power of two at least pointer alignment");
    if (size > std::numeric_limits<std::size_t>::max() - (alignment - 1U))
        throw std::length_error("Tensor aligned allocation size overflows");
    size = (size + alignment - 1U) & ~(alignment - 1U);
#ifdef _WIN32
    return _aligned_malloc(size, alignment);
#else
    return std::aligned_alloc(alignment, size);
#endif
}
void Tensor::aligned_free(void* ptr) noexcept {
    if (!ptr) return;
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

Tensor::Tensor(std::vector<std::size_t> shape, TensorDType dtype, Unit unit,
               std::string coord_frame, TensorPolicy policy)
    : shape_(std::move(shape)),
      dtype_(dtype),
      unit_(std::move(unit)),
      coord_frame_(std::move(coord_frame)),
      policy_(policy) {
    size_ = 1;
    if (std::find(shape_.begin(), shape_.end(), 0U) != shape_.end()) size_ = 0;
    for (const auto dim : shape_) {
        if (size_ != 0 && dim > std::numeric_limits<std::size_t>::max() / size_)
            throw std::length_error("Tensor element count overflows");
        size_ *= dim;
    }
    if (size_ > std::numeric_limits<std::size_t>::max() / sizeof(double))
        throw std::length_error("Tensor byte count overflows");
    if (size_ > 0) {
        const std::size_t bytes = size_ * sizeof(double);
        void* mem = aligned_alloc(bytes, policy_.alignment ? policy_.alignment : 64);
        if (!mem) throw std::bad_alloc();
        data_.reset(static_cast<std::uint8_t*>(mem));
    }
}

double* Tensor::float64_data() noexcept {
    return (dtype_ == TensorDType::kFloat64) ? reinterpret_cast<double*>(data_.get()) : nullptr;
}
const double* Tensor::float64_data() const noexcept {
    return (dtype_ == TensorDType::kFloat64) ? reinterpret_cast<const double*>(data_.get())
                                             : nullptr;
}
std::int64_t* Tensor::int64_data() noexcept {
    return (dtype_ == TensorDType::kInt64) ? reinterpret_cast<std::int64_t*>(data_.get()) : nullptr;
}
const std::int64_t* Tensor::int64_data() const noexcept {
    return (dtype_ == TensorDType::kInt64) ? reinterpret_cast<const std::int64_t*>(data_.get())
                                           : nullptr;
}

std::size_t Tensor::index_to_offset(const std::vector<std::size_t>& indices) const noexcept {
    if (indices.size() != shape_.size()) return SIZE_MAX;
    std::size_t off = 0, stride = 1;
    for (std::size_t i = shape_.size(); i > 0; --i) {
        std::size_t idx = i - 1;
        if (indices[idx] >= shape_[idx]) return SIZE_MAX;
        off += indices[idx] * stride;
        stride *= shape_[idx];
    }
    return off;
}
bool Tensor::copy_from(std::span<const double> src) noexcept {
    if (src.size() != size_ || dtype_ != TensorDType::kFloat64 || !data_) return false;
    std::memcpy(data_.get(), src.data(), size_ * sizeof(double));
    return true;
}
bool Tensor::copy_from(std::span<const std::int64_t> src) noexcept {
    if (src.size() != size_ || dtype_ != TensorDType::kInt64 || !data_) return false;
    std::memcpy(data_.get(), src.data(), size_ * sizeof(std::int64_t));
    return true;
}
bool Tensor::operator==(const Tensor& rhs) const noexcept {
    if (shape_ != rhs.shape_ || dtype_ != rhs.dtype_ || unit_ != rhs.unit_ ||
        coord_frame_ != rhs.coord_frame_)
        return false;
    if (size_ != rhs.size_) return false;
    if (size_ == 0) return true;
    if (!data_ || !rhs.data_) return !data_ && !rhs.data_;
    return std::memcmp(data_.get(), rhs.data_.get(), size_ * sizeof(double)) == 0;
}

// P0 修复：完整 JSON round-trip（shape+dtype+unit+coord_frame）
std::string Tensor::to_json() const {
    std::ostringstream oss;
    oss << "{\"shape\":[";
    for (std::size_t i = 0; i < shape_.size(); ++i) {
        if (i) oss << ",";
        oss << shape_[i];
    }
    oss << "],\"dtype\":\"" << (dtype_ == TensorDType::kFloat64 ? "float64" : "int64") << "\"";
    oss << ",\"unit\":\"" << unit_.to_string() << "\",\"coord_frame\":\"" << coord_frame_ << "\"";
    oss << ",\"size\":" << size_ << "}";
    return oss.str();
}
Tensor Tensor::from_json(std::string_view json) {
    auto get_str = [&](const char* key, std::string& out) {
        auto p = json.find(key);
        if (p != std::string_view::npos) {
            auto s = p + strlen(key);
            auto e = json.find('"', s);
            if (e != std::string_view::npos) out = std::string(json.substr(s, e - s));
        }
    };

    // dimensions
    std::vector<std::size_t> dimensions;
    auto sp = json.find("\"shape\":[");
    if (sp == std::string_view::npos) return {};
    auto se = json.find(']', sp);
    if (se == std::string_view::npos) return {};
    std::size_t n = 0;
    for (auto i = sp + 9; i < se; ++i) {
        if (json[i] >= '0' && json[i] <= '9')
            n = n * 10 + static_cast<std::size_t>(json[i] - '0');
        else if (json[i] == ',') {
            if (n) {
                dimensions.push_back(n);
                n = 0;
            }
        }
    }
    if (n) dimensions.push_back(n);

    // element_type
    std::string dtype_str;
    get_str("\"dtype\":\"", dtype_str);
    TensorDType element_type = (dtype_str == "int64") ? TensorDType::kInt64 : TensorDType::kFloat64;

    // unit + coord_frame
    std::string unit_str, coord_str;
    get_str("\"unit\":\"", unit_str);
    get_str("\"coord_frame\":\"", coord_str);

    return Tensor(std::move(dimensions), element_type, Unit::from_string(unit_str),
                  std::move(coord_str));
}

}  // namespace core
}  // namespace openocean
