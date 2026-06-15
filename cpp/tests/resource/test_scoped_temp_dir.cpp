/// @file test_scoped_temp_dir.cpp
/// @brief ScopedTempDir 的完整测试。

#include "openocean/resource/scoped_temp_dir.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>

using namespace openocean::resource;

TEST_CASE("ScopedTempDir: 构造创建目录", "[resource]") {
    ScopedTempDir dir("oo_test_");
    REQUIRE(dir.valid());
    REQUIRE_FALSE(dir.path().empty());
    // 目录应存在
    REQUIRE(std::filesystem::exists(dir.path()));
}

TEST_CASE("ScopedTempDir: 默认前缀", "[resource]") {
    ScopedTempDir dir;
    REQUIRE(dir.valid());
    REQUIRE(dir.path().find("openocean_") != std::string::npos);
}

TEST_CASE("ScopedTempDir: 析构删除目录", "[resource]") {
    std::string path;
    {
        ScopedTempDir dir("oo_del_");
        path = dir.path();
        REQUIRE(std::filesystem::exists(path));
        // 在目录中创建文件
        std::ofstream f(path + "/test.txt");
        f << "hello";
        f.close();
        REQUIRE(std::filesystem::exists(path + "/test.txt"));
    }
    // 析构后目录应被删除
    REQUIRE_FALSE(std::filesystem::exists(path));
}

TEST_CASE("ScopedTempDir: release 放弃所有权", "[resource]") {
    std::string path;
    {
        ScopedTempDir dir("oo_rel_");
        path = dir.path();
        (void)dir.release();
        REQUIRE(dir.valid());  // path() 仍返回路径
    }
    // 析构后目录应仍存在（所有权已释放）
    REQUIRE(std::filesystem::exists(path));
    // 清理
    std::filesystem::remove_all(path);
}

TEST_CASE("ScopedTempDir: 移动构造", "[resource]") {
    ScopedTempDir d1("oo_mv1_");
    std::string p1 = d1.path();
    REQUIRE(std::filesystem::exists(p1));

    ScopedTempDir d2 = std::move(d1);
    REQUIRE_FALSE(d1.valid());           // 源失效
    REQUIRE(d2.valid());                 // 目标有效
    REQUIRE(d2.path() == p1);            // 相同路径
    REQUIRE(std::filesystem::exists(p1)); // 目录仍存在
}

TEST_CASE("ScopedTempDir: 移动赋值", "[resource]") {
    ScopedTempDir d1("oo_ma1_");
    std::string p1 = d1.path();

    ScopedTempDir d2("oo_ma2_");
    std::string p2 = d2.path();

    d2 = std::move(d1);
    // d1 的目录被接管，d2 原先的目录被删除
    REQUIRE(std::filesystem::exists(p1));
    REQUIRE_FALSE(std::filesystem::exists(p2));
    REQUIRE(d2.path() == p1);
}

TEST_CASE("ScopedTempDir: 不同前缀隔离", "[resource]") {
    ScopedTempDir a("prefix_a_");
    ScopedTempDir b("prefix_b_");
    REQUIRE(a.path() != b.path());
}

TEST_CASE("ScopedTempDir: 可在目录中创建子目录", "[resource]") {
    ScopedTempDir dir("oo_sub_");
    auto subdir = dir.path() + "/subdir";
    std::filesystem::create_directory(subdir);
    REQUIRE(std::filesystem::exists(subdir));
}
