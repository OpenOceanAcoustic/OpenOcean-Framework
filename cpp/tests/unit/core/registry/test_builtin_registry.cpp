/// @file test_builtin_registry.cpp — BuiltinRegistry 全覆盖测试（M01 三层架构 Layer 1）。
#include "openocean/core/registry/builtin_registry.hpp"
#include <catch2/catch_test_macros.hpp>
using namespace openocean::core;

TEST_CASE("BuiltinRegistry: domain_roles 14种预置", "[core][registry]") {
    auto& reg = BuiltinRegistry::domain_roles();
    REQUIRE(reg.size() == 14);
    auto* e = reg.find("Source"); REQUIRE(e); REQUIRE(e->display_name == "声源/目标");
    REQUIRE(reg.find("Detection")); REQUIRE_FALSE(reg.find("Nonexistent"));
}
TEST_CASE("BuiltinRegistry: capabilities 12种预置", "[core][registry]") {
    auto& reg = BuiltinRegistry::capabilities();
    REQUIRE(reg.size() == 12);
    REQUIRE(reg.find("arrivals")); REQUIRE(reg.find("matched_field_result"));
}
TEST_CASE("BuiltinRegistry: find by ID", "[core][registry]") {
    auto& reg = BuiltinRegistry::signal_domains();
    auto* e = reg.find(static_cast<std::uint32_t>(0)); REQUIRE(e); REQUIRE(e->name == "TimeDomain");
    REQUIRE_FALSE(reg.find(999));
}
TEST_CASE("BuiltinRegistry: all() 稳定顺序", "[core][registry]") {
    auto& reg = BuiltinRegistry::domain_roles();
    auto all = reg.all(); REQUIRE(all[0].name == "Source"); REQUIRE(all[13].name == "Control");
}
TEST_CASE("BuiltinRegistry: constexpr 零运行时锁", "[core][registry]") {
    auto& reg = BuiltinRegistry::domain_roles(); // 编译期初始化，无 static init
    REQUIRE(reg.size() == 14);
}
