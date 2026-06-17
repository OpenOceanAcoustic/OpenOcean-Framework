/// @file tensor.cpp — Tensor 实现（M01）。
#include "openocean/core/tensor/tensor.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <numeric>
#include <sstream>

namespace openocean { namespace core {

Tensor::Tensor(std::vector<std::size_t> shape, TensorDType dtype, Unit unit,
               std::string coord_frame, TensorPolicy policy)
    : shape_(std::move(shape)), dtype_(dtype), unit_(std::move(unit))
    , coord_frame_(std::move(coord_frame)), policy_(policy)
{
    size_ = 1;
    for (auto dim : shape_) size_ *= dim;
    if (size_ > 0) data_.resize(size_ * 8);
}

double* Tensor::float64_data() noexcept {
    return (dtype_ == TensorDType::kFloat64)
        ? reinterpret_cast<double*>(data_.data()) : nullptr;
}
const double* Tensor::float64_data() const noexcept {
    return (dtype_ == TensorDType::kFloat64)
        ? reinterpret_cast<const double*>(data_.data()) : nullptr;
}
std::int64_t* Tensor::int64_data() noexcept {
    return (dtype_ == TensorDType::kInt64)
        ? reinterpret_cast<std::int64_t*>(data_.data()) : nullptr;
}
const std::int64_t* Tensor::int64_data() const noexcept {
    return (dtype_ == TensorDType::kInt64)
        ? reinterpret_cast<const std::int64_t*>(data_.data()) : nullptr;
}

std::size_t Tensor::index_to_offset(const std::vector<std::size_t>& indices) const noexcept {
    if (indices.size() != shape_.size()) return SIZE_MAX;
    std::size_t off = 0;
    std::size_t stride = 1;
    for (std::size_t i = shape_.size(); i > 0; --i) {
        std::size_t idx = i - 1;
        if (indices[idx] >= shape_[idx]) return SIZE_MAX;
        off += indices[idx] * stride;
        stride *= shape_[idx];
    }
    return off;
}

bool Tensor::copy_from(std::span<const double> src) noexcept {
    if (src.size() != size_ || dtype_ != TensorDType::kFloat64) return false;
    std::memcpy(data_.data(), src.data(), size_ * sizeof(double));
    return true;
}
bool Tensor::copy_from(std::span<const std::int64_t> src) noexcept {
    if (src.size() != size_ || dtype_ != TensorDType::kInt64) return false;
    std::memcpy(data_.data(), src.data(), size_ * sizeof(std::int64_t));
    return true;
}

bool Tensor::operator==(const Tensor& rhs) const noexcept {
    return shape_ == rhs.shape_ && dtype_ == rhs.dtype_ && unit_ == rhs.unit_
        && coord_frame_ == rhs.coord_frame_ && data_ == rhs.data_;
}

std::string Tensor::to_json() const {
    std::ostringstream oss;
    oss << "{\"shape\":[";
    for (std::size_t i = 0; i < shape_.size(); ++i) {
        if (i > 0) oss << ",";
        oss << shape_[i];
    }
    oss << "],\"dtype\":\"" << (dtype_ == TensorDType::kFloat64 ? "float64" : "int64")
        << "\",\"unit\":\"" << unit_.to_string()
        << "\",\"coord_frame\":\"" << coord_frame_
        << "\",\"size\":" << size_ << "}";
    return oss.str();
}

Tensor Tensor::from_json(std::string_view json) noexcept {
    auto pos = json.find("\"shape\":[");
    if (pos == std::string_view::npos) return {};
    auto end = json.find("]", pos);
    if (end == std::string_view::npos) return {};

    std::vector<std::size_t> shape;
    std::size_t num = 0;
    for (std::size_t i = pos + 9; i < end; ++i) {
        char c = json[i];
        if (c >= '0' && c <= '9') {
            num = num * 10 + static_cast<std::size_t>(c - '0');
        } else if (c == ',') {
            if (num > 0) { shape.push_back(num); num = 0; }
        }
    }
    if (num > 0) shape.push_back(num);
    return Tensor(std::move(shape), TensorDType::kFloat64);
}

}} // namespace
