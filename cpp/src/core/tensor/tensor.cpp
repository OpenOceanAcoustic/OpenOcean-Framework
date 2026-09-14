/// @file tensor.cpp — Tensor 实现（M01，P0 round-trip + P1 对齐修复）。
#include "openocean/core/tensor/tensor.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <sstream>
#include <stdexcept>

#include "openocean/io/json.hpp"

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
    if (dtype_ != TensorDType::kFloat64 && dtype_ != TensorDType::kInt64)
        throw std::invalid_argument("Unknown Tensor dtype");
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
        std::memset(mem, 0, bytes);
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

nlohmann::json TensorDescriptor::to_json_object() const {
    auto value = nlohmann::json{{"shape", shape},
                                {"dtype", dtype == TensorDType::kFloat64 ? "float64" : "int64"},
                                {"unit", unit.to_json_object()},
                                {"coord_frame", coordinate_frame},
                                {"size", element_count}};
    if (dtype != TensorDType::kFloat64 && dtype != TensorDType::kInt64)
        throw std::invalid_argument("Unknown Tensor dtype");
    auto checked = from_json_object(value);
    if (!checked.ok()) throw std::invalid_argument(checked.status().message());
    return value;
}
Result<TensorDescriptor> TensorDescriptor::from_json_object(const nlohmann::json& value) try {
    if (!value.is_object() || value.size() != 5 || !value.at("shape").is_array() ||
        value.at("shape").size() > 64 || !value.at("dtype").is_string() ||
        !value.at("coord_frame").is_string())
        throw std::invalid_argument("Invalid Tensor metadata");
    auto size = [](const nlohmann::json& number) {
        if (!number.is_number_integer() ||
            (!number.is_number_unsigned() && number.get<std::int64_t>() < 0))
            throw std::invalid_argument("Tensor size must be a nonnegative integer");
        auto n = number.get<std::uint64_t>();
        if (n > std::numeric_limits<std::size_t>::max())
            throw std::length_error("Tensor dimension overflow");
        return static_cast<std::size_t>(n);
    };
    TensorDescriptor out;
    for (const auto& dim : value.at("shape")) out.shape.push_back(size(dim));
    auto dtype = value.at("dtype").get<std::string>();
    if (dtype != "float64" && dtype != "int64") throw std::invalid_argument("Unknown Tensor dtype");
    out.dtype = dtype == "float64" ? TensorDType::kFloat64 : TensorDType::kInt64;
    auto unit = Unit::from_json_object(value.at("unit"));
    if (!unit.ok()) return Result<TensorDescriptor>::Error(unit.status());
    out.unit = std::move(unit).value();
    out.coordinate_frame = value.at("coord_frame").get<std::string>();
    out.element_count = size(value.at("size"));
    std::size_t count = std::find(out.shape.begin(), out.shape.end(), 0) != out.shape.end() ? 0 : 1;
    for (auto dim : out.shape) {
        if (count && dim > SIZE_MAX / count) throw std::length_error("Tensor shape overflow");
        count *= dim;
    }
    if (out.shape.empty() && out.element_count == 0) count = 0;  // Default empty Tensor metadata.
    if (count != out.element_count || count > SIZE_MAX / sizeof(double))
        throw std::invalid_argument(
            "Tensor size does not match shape or exceeds addressable bytes");
    return Result<TensorDescriptor>::Ok(std::move(out));
} catch (const std::exception& e) {
    return Result<TensorDescriptor>::Error(ErrorCode::kParseError, e.what());
}
Result<TensorDescriptor> TensorDescriptor::parse_json(std::string_view bytes) {
    auto json = io::parse_json(bytes);
    if (!json.ok()) return Result<TensorDescriptor>::Error(json.status());
    return from_json_object(json.value());
}
TensorDescriptor Tensor::descriptor() const { return {shape_, dtype_, unit_, coord_frame_, size_}; }
nlohmann::json Tensor::to_json_object() const { return descriptor().to_json_object(); }
std::string Tensor::to_json() const { return to_json_object().dump(); }
Result<Tensor> Tensor::from_json_object(const nlohmann::json& value) try {
    auto metadata = TensorDescriptor::from_json_object(value);
    if (!metadata.ok()) return Result<Tensor>::Error(metadata.status());
    auto d = std::move(metadata).value();
    // Text metadata cannot authorize unbounded allocation. Larger tensors use
    // explicit constructors under their owner's resource budget.
    if (d.element_count > 16U * 1024U * 1024U / sizeof(double))
        throw std::length_error("Tensor metadata importer exceeds 16 MiB allocation budget");
    if (d.shape.empty() && d.element_count == 0) {
        Tensor result;
        result.dtype_ = d.dtype;
        result.unit_ = d.unit;
        result.coord_frame_ = std::move(d.coordinate_frame);
        return Result<Tensor>::Ok(std::move(result));
    }
    return Result<Tensor>::Ok(
        Tensor(std::move(d.shape), d.dtype, d.unit, std::move(d.coordinate_frame)));
} catch (const std::exception& e) {
    return Result<Tensor>::Error(ErrorCode::kParseError, e.what());
}
Result<Tensor> Tensor::parse_json(std::string_view bytes) {
    auto json = io::parse_json(bytes);
    if (!json.ok()) return Result<Tensor>::Error(json.status());
    return from_json_object(json.value());
}
Tensor Tensor::from_json(std::string_view bytes) {
    auto result = parse_json(bytes);
    if (!result.ok()) throw std::invalid_argument(result.status().message());
    return std::move(result).value();
}

}  // namespace core
}  // namespace openocean
