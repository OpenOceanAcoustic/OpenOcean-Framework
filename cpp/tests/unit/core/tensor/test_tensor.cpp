/// @file test_tensor.cpp — Tensor 全覆盖测试（P0 round-trip + P1 对齐验证）。
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "openocean/core/tensor/tensor.hpp"

using namespace openocean::core;

TEST_CASE("Tensor: 构造+元数据", "[core][tensor]") {
    Tensor t({10, 20}, TensorDType::kFloat64, Unit::meters(), "WGS84");
    REQUIRE(t.ndim() == 2);
    REQUIRE(t.size() == 200);
    REQUIRE(t.unit() == Unit::meters());
    REQUIRE(t.coordinate_frame() == "WGS84");
}
TEST_CASE("Tensor: 数据读写", "[core][tensor]") {
    Tensor t({3}, TensorDType::kFloat64);
    t.float64_data()[0] = 1.5;
    REQUIRE(t.float64_data()[0] == Catch::Approx(1.5));
    REQUIRE(t.int64_data() == nullptr);  // dtype不匹配
}
TEST_CASE("Tensor: index_to_offset", "[core][tensor]") {
    Tensor t({3, 2}, TensorDType::kFloat64);
    REQUIRE(t.index_to_offset({0, 0}) == 0);
    REQUIRE(t.index_to_offset({0, 1}) == 1);
    REQUIRE(t.index_to_offset({1, 0}) == 2);
    REQUIRE(t.index_to_offset({3, 0}) == SIZE_MAX);
}
TEST_CASE("Tensor: copy_from + span", "[core][tensor]") {
    Tensor t({2}, TensorDType::kFloat64);
    double d[] = {1, 2};
    REQUIRE(t.copy_from(std::span<const double>(d, 2)));
    REQUIRE(t.float64_data()[1] == Catch::Approx(2.0));
    REQUIRE_FALSE(t.copy_from(std::span<const double>(d, 3)));  // size mismatch
}
TEST_CASE("Tensor: P0 JSON round-trip (含dtype/unit/coord)", "[core][tensor]") {
    Tensor t({3, 5}, TensorDType::kFloat64, Unit::meters(), "UTM50N");
    auto j = t.to_json();
    REQUIRE(j.find("\"unit\":\"m\"") != std::string::npos);
    auto t2 = Tensor::from_json(j);
    REQUIRE(t2.shape() == std::vector<std::size_t>{3, 5});
    REQUIRE(t2.dtype() == TensorDType::kFloat64);
    REQUIRE(t2.unit() == Unit::meters());
    REQUIRE(t2.coordinate_frame() == "UTM50N");
}
TEST_CASE("Tensor: 默认构造 empty", "[core][tensor]") {
    Tensor t;
    REQUIRE(t.empty());
    REQUIRE(t.size() == 0);
}

TEST_CASE("Tensor allocation rounds alignment and rejects overflow", "[core][tensor][defensive]") {
    for (const std::size_t size : {1U, 2U, 7U, 8U, 9U}) {
        Tensor tensor({size}, TensorDType::kFloat64);
        REQUIRE(reinterpret_cast<std::uintptr_t>(tensor.float64_data()) % 64U == 0);
        tensor.float64_data()[size - 1U] = 42;
        REQUIRE(tensor.float64_data()[size - 1U] == 42);
    }
    const auto maximum = std::numeric_limits<std::size_t>::max();
    REQUIRE_THROWS_AS(Tensor({maximum, 2}, TensorDType::kFloat64), std::length_error);
    REQUIRE_THROWS_AS(Tensor({maximum / 8 + 1}, TensorDType::kFloat64), std::length_error);
    REQUIRE_THROWS_AS(Tensor({maximum / 8}, TensorDType::kFloat64), std::length_error);
    REQUIRE_THROWS_AS(
        Tensor({1}, TensorDType::kFloat64, Unit::dimensionless(), "", TensorPolicy{.alignment = 3}),
        std::invalid_argument);
    REQUIRE(Tensor({maximum, 0, maximum}, TensorDType::kFloat64).empty());
}
