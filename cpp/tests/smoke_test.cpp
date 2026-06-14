/// @file smoke_test.cpp
/// @brief 最简冒烟测试：验证 openocean_core 库能正确链接。
/// 如果此测试失败，说明 CMake 配置或库编译本身有问题。

#include <catch2/catch_test_macros.hpp>

TEST_CASE("smoke: 库链接正常", "[smoke]") {
    // 此测试仅检查可执行文件能成功运行
    REQUIRE(true);
}
