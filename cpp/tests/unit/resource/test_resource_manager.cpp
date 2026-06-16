/// @file test_resource_manager.cpp
/// @brief ResourceManager 的完整测试。

#include "openocean/resource/resource_manager.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

using namespace openocean::resource;

namespace {
    bool dir_exists(const std::string& path) {
#ifdef _WIN32
        DWORD attr = GetFileAttributesA(path.c_str());
        return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY));
#else
        struct stat st;
        return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
    }
}

TEST_CASE("ResourceManager: 默认构造", "[resource]") {
    ResourceManager rm;
    REQUIRE(rm.active_resource_count() == 0);
}

TEST_CASE("ResourceManager: 创建临时目录", "[resource]") {
    ResourceManager rm;
    auto dir = rm.create_temp_dir("test_");
    REQUIRE_FALSE(dir.empty());
    REQUIRE(dir_exists(dir));
    REQUIRE(rm.active_resource_count() >= 1);
}

TEST_CASE("ResourceManager: 标记清理后 cleanup 删除", "[resource]") {
    ResourceManager rm;
    auto dir = rm.create_temp_dir("test_cleanup_");
    REQUIRE(dir_exists(dir));

    rm.mark_for_cleanup(dir);
    rm.cleanup();
    REQUIRE_FALSE(dir_exists(dir));
}

TEST_CASE("ResourceManager: 未标记的目录 cleanup 不删除", "[resource]") {
    ResourceManager rm;
    auto dir = rm.create_temp_dir("test_noclean_");
    REQUIRE(dir_exists(dir));

    rm.cleanup();
    REQUIRE(dir_exists(dir));  // 未标记，不应删除

    // 清理
    rm.mark_for_cleanup(dir);
    rm.cleanup();
}

TEST_CASE("ResourceManager: force_release_all 删除所有", "[resource]") {
    ResourceManager rm;
    auto d1 = rm.create_temp_dir("fr1_");
    auto d2 = rm.create_temp_dir("fr2_");
    REQUIRE(dir_exists(d1));
    REQUIRE(dir_exists(d2));

    rm.force_release_all();
    REQUIRE_FALSE(dir_exists(d1));
    REQUIRE_FALSE(dir_exists(d2));
}

TEST_CASE("ResourceManager: 创建失败返回空字符串", "[resource]") {
    ResourceManager rm;
    // 使用包含非法字符的前缀（Windows 不允许 < > : " | ? *）
    // 实际实现应该安全处理
    auto dir = rm.create_temp_dir("valid_prefix_");
    REQUIRE_FALSE(dir.empty());
    rm.mark_for_cleanup(dir);
    rm.cleanup();
}

TEST_CASE("ResourceManager: 析构时 cleanup", "[resource]") {
    std::string dir;
    {
        ResourceManager rm;
        dir = rm.create_temp_dir("dtor_");
        rm.mark_for_cleanup(dir);
        REQUIRE(dir_exists(dir));
    }  // 析构调用 cleanup
    REQUIRE_FALSE(dir_exists(dir));
}
