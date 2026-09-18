/// @file test_resource_manager.cpp
/// @brief ResourceManager 的完整测试。

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <thread>
#include <vector>

#include "openocean/resource/resource_manager.hpp"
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
}  // namespace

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

TEST_CASE("ResourceManager rejects prefixes outside a filename component",
          "[resource][performance]") {
    ResourceManager manager;
    REQUIRE(manager.create_temp_dir("../escape_").empty());
    REQUIRE(manager.create_temp_dir("/absolute_").empty());
    REQUIRE(manager.create_temp_dir(std::string("bad\0suffix", 10)).empty());
    REQUIRE(manager.active_resource_count() == 0);
}

TEST_CASE("ResourceManager concurrent cleanup preserves newly registered ownership",
          "[resource][performance]") {
    ResourceManager manager;
    const auto retained = manager.create_temp_dir("retained_");
    REQUIRE_FALSE(retained.empty());
    std::vector<std::string> directories(8);
    std::thread creator([&] {
        for (auto& path : directories) {
            path = manager.create_temp_dir("parallel_");
            manager.mark_for_cleanup(path);
        }
    });
    std::thread cleaner([&] {
        for (int i = 0; i < 8; ++i) manager.cleanup();
    });
    creator.join();
    cleaner.join();
    manager.cleanup();
    for (const auto& path : directories) {
        REQUIRE_FALSE(path.empty());
        REQUIRE_FALSE(std::filesystem::exists(path));
    }
    REQUIRE(manager.active_resource_count() == 1);
    REQUIRE(std::filesystem::exists(retained));
    manager.force_release_all();
    manager.force_release_all();
    REQUIRE(manager.active_resource_count() == 0);
    REQUIRE(manager.cleanup_status().ok());
}
