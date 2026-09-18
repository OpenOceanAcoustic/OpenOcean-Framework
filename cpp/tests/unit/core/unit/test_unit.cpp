/// @file test_unit.cpp — Unit + UnitRegistry 全覆盖测试（P0 修复验证）。
#include <atomic>
#include <barrier>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <thread>
#include <vector>

#include "openocean/core/unit/unit.hpp"
#include "openocean/core/unit/unit_registry.hpp"

using namespace openocean::core;

TEST_CASE("Unit: P0 fix - dB/deg/dimensionless 不相等", "[core][unit]") {
    REQUIRE_FALSE(Unit::decibels() == Unit::degrees());
    REQUIRE_FALSE(Unit::decibels() == Unit::dimensionless());
    REQUIRE_FALSE(Unit::degrees() == Unit::dimensionless());
    REQUIRE_FALSE(Unit::nepers_per_meter() == Unit::dimensionless());
}
TEST_CASE("Unit: SI 基本单位", "[core][unit]") {
    REQUIRE(Unit::meters().meter_exp() == 1);
    REQUIRE(Unit::seconds().second_exp() == 1);
    REQUIRE(Unit::dimensionless().is_dimensionless());
}
TEST_CASE("Unit: 复合运算", "[core][unit]") {
    REQUIRE(Unit::meters() / Unit::seconds() == Unit::meters_per_second());
}
TEST_CASE("Unit: 转换因子", "[core][unit]") {
    REQUIRE(Unit::kilohertz().conversion_factor_to(Unit::hertz()) == Catch::Approx(1000.0));
}
TEST_CASE("Unit: dB→Hz 转换返回NaN（语义不兼容）", "[core][unit]") {
    REQUIRE(std::isnan(Unit::decibels().conversion_factor_to(Unit::hertz())));
}
TEST_CASE("Unit: 序列化 round-trip", "[core][unit]") {
    for (auto& u : {Unit::meters(), Unit::kilohertz(), Unit::decibels(), Unit::degrees()})
        REQUIRE(Unit::from_string(u.to_string()) == u);
}
TEST_CASE("UnitRegistry: 声学单例查询", "[core][unit]") {
    auto& common = UnitRegistry::common();
    auto r = common.from_string("kHz");
    REQUIRE(r.ok());
    REQUIRE(r.value() == Unit::kilohertz());
    auto r2 = common.from_string("unknown_xyz");
    REQUIRE(!r2.ok());
}
TEST_CASE("Unit: hash 一致性", "[core][unit]") {
    REQUIRE(Unit::meters().hash() == Unit::meters().hash());
}

TEST_CASE("UnitRegistry initializes concurrently and owns returned names",
          "[core][unit][concurrency]") {
    std::barrier ready(8);
    std::atomic<bool> valid{true};
    std::vector<std::jthread> callers;
    for (int i = 0; i < 8; ++i) {
        callers.emplace_back([&] {
            ready.arrive_and_wait();
            for (int n = 0; n < 100; ++n) {
                const auto si = UnitRegistry::si().from_string("m");
                const auto acoustic = UnitRegistry::common().from_string("kHz");
                if (!si.ok() || si.value() != Unit::meters() || !acoustic.ok() ||
                    acoustic.value() != Unit::kilohertz())
                    valid = false;
            }
        });
    }
    callers.clear();
    REQUIRE(valid.load());
    UnitRegistry registry;
    registry.register_unit("original metre name", Unit::meters());
    const auto saved_name = registry.to_string(Unit::meters());
    std::jthread writer([&] {
        for (int n = 0; n < 100; ++n)
            registry.register_unit("replacement metre name " + std::to_string(n), Unit::meters());
    });
    writer.join();
    REQUIRE(saved_name == "original metre name");
    REQUIRE(registry.to_string(Unit::meters()) == "replacement metre name 99");
}
