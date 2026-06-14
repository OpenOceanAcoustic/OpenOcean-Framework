/// @file test_version.cpp
/// @brief Version 和 BuildInfo 的单元测试。

#include "openocean/version.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;

// =============================================================================
// Version
// =============================================================================

TEST_CASE("Version: 默认构造", "[version]") {
    Version v;
    REQUIRE(v.major == 0);
    REQUIRE(v.minor == 1);
    REQUIRE(v.patch == 0);
}

TEST_CASE("Version: to_string 格式", "[version]") {
    Version v{1, 2, 3};
    REQUIRE(v.to_string() == "1.2.3");
}

TEST_CASE("Version: 相等比较", "[version]") {
    Version a{1, 0, 0};
    Version b{1, 0, 0};
    Version c{2, 0, 0};
    REQUIRE(a == b);
    REQUIRE(a != c);
}

TEST_CASE("Version: 三路比较（排序）", "[version]") {
    Version v1{1, 0, 0};
    Version v2{1, 1, 0};
    Version v3{2, 0, 0};

    REQUIRE(v1 < v2);
    REQUIRE(v2 < v3);
    REQUIRE(v1 < v3);
}

// =============================================================================
// library_version
// =============================================================================

TEST_CASE("library_version: 返回非零版本号", "[version]") {
    Version v = library_version();
    // 当前版本为 0.1.0
    REQUIRE(v.major == 0);
    REQUIRE(v.minor >= 1);
}

// =============================================================================
// BuildInfo
// =============================================================================

TEST_CASE("BuildInfo: 构建时间非空", "[version]") {
    BuildInfo info = build_info();
    REQUIRE_FALSE(info.compiler.empty());
    REQUIRE_FALSE(info.compiler_version.empty());
    REQUIRE_FALSE(info.build_type.empty());
    REQUIRE_FALSE(info.build_time.empty());
}

TEST_CASE("BuildInfo: to_string 非空且包含关键词", "[version]") {
    std::string s = build_info().to_string();
    REQUIRE_FALSE(s.empty());
    REQUIRE(s.find("OpenOcean") != std::string::npos);
}
