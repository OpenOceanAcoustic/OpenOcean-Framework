/// @file test_scoped_temp_dir.cpp
/// @brief ScopedTempDir 的完整测试。

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>

#include "openocean/resource/scoped_temp_dir.hpp"

using namespace openocean::resource;

TEST_CASE("ScopedTempDir: nested activations own distinct directories under their run root",
          "[resource][domain]") {
    ScopedTempDir run("oo_domain_run_");
    std::string first_path;
    {
        ScopedTempDir first("activation_", run.path());
        ScopedTempDir second("activation_", run.path());
        first_path = first.path();
        CHECK(first.path() != second.path());
        CHECK(std::filesystem::path(first.path()).parent_path() == run.path());
        std::ofstream(first.path() + "/result.json") << "first";
        std::ofstream(second.path() + "/result.json") << "second";
        REQUIRE(first.cleanup().ok());
        CHECK(std::filesystem::exists(second.path() + "/result.json"));
    }
    CHECK_FALSE(std::filesystem::exists(first_path));
    CHECK(std::filesystem::is_empty(run.path()));
}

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
    REQUIRE_FALSE(d1.valid());             // 源失效
    REQUIRE(d2.valid());                   // 目标有效
    REQUIRE(d2.path() == p1);              // 相同路径
    REQUIRE(std::filesystem::exists(p1));  // 目录仍存在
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

TEST_CASE("ScopedTempDir explicit cleanup is idempotent and prefixes cannot escape",
          "[resource][defensive]") {
    ScopedTempDir directory;
    const auto path = directory.path();
    REQUIRE(directory.cleanup().ok());
    REQUIRE_FALSE(std::filesystem::exists(path));
    REQUIRE(directory.cleanup().ok());
    REQUIRE_THROWS_AS(ScopedTempDir("../escape"), std::invalid_argument);
    REQUIRE_THROWS_AS(ScopedTempDir("..\\escape"), std::invalid_argument);
    REQUIRE_THROWS_AS(ScopedTempDir(std::string("bad\0prefix", 10)), std::invalid_argument);
}

#ifndef _WIN32
TEST_CASE("ScopedTempDir never follows directory symlinks into unrelated resources",
          "[resource][defensive]") {
    ScopedTempDir outside("oo_outside_");
    const auto retained = std::filesystem::path(outside.path()) / "retained.txt";
    {
        std::ofstream file(retained);
        file << "must survive";
    }
    {
        ScopedTempDir managed("oo_managed_");
        std::filesystem::create_directory_symlink(outside.path(),
                                                  std::filesystem::path(managed.path()) / "link");
        REQUIRE(managed.cleanup().ok());
    }
    REQUIRE(std::filesystem::exists(retained));
}
#endif

#include <cstdlib>
#include <optional>

namespace {
struct TemporaryDirectoryEnvironment {
#ifdef _WIN32
    const char* key = "TMP";
#else
    const char* key = "TMPDIR";
#endif
    std::optional<std::string> previous;
    explicit TemporaryDirectoryEnvironment(const std::string& path) {
        if (const auto* value = std::getenv(key)) previous = value;
#ifdef _WIN32
        REQUIRE(_putenv_s(key, path.c_str()) == 0);
#else
        REQUIRE(setenv(key, path.c_str(), 1) == 0);
#endif
    }
    ~TemporaryDirectoryEnvironment() {
#ifdef _WIN32
        const auto result = _putenv_s(key, previous ? previous->c_str() : "");
#else
        const auto result = previous ? setenv(key, previous->c_str(), 1) : unsetenv(key);
#endif
        if (result != 0)
            std::terminate();  // Test fixture cannot continue with corrupted process environment.
    }
};
}  // namespace

TEST_CASE("ScopedTempDir cleanup failure is observable and move preserves retry ownership",
          "[resource][defensive]") {
    ScopedTempDir parent("oo_cleanup_parent_");
    std::optional<ScopedTempDir> managed;
    {
        TemporaryDirectoryEnvironment environment(parent.path());
        managed.emplace("child_");
    }
    const auto original = managed->path();
    const auto parked = parent.path() + "_parked";
    std::filesystem::rename(parent.path(), parked);
    {
        std::ofstream blocker(parent.path());
        blocker << "not a directory";
    }
    REQUIRE(managed->cleanup().is_error());
    ScopedTempDir incoming("oo_incoming_");
    const auto incoming_path = incoming.path();
    const auto failures = ScopedTempDir::cleanup_failure_count();
    *managed = std::move(incoming);
    REQUIRE(managed->path() == incoming_path);
    REQUIRE(incoming.path() == original);
    REQUIRE(ScopedTempDir::cleanup_failure_count() == failures + 1);
    REQUIRE(incoming.cleanup().is_error());
    REQUIRE(std::filesystem::remove(parent.path()));
    std::filesystem::rename(parked, parent.path());
    REQUIRE(incoming.cleanup().ok());
    REQUIRE_FALSE(std::filesystem::exists(original));

    {
        TemporaryDirectoryEnvironment environment(parent.path());
        managed.emplace("destructor_");
    }
    std::filesystem::rename(parent.path(), parked);
    {
        std::ofstream blocker(parent.path());
        blocker << "not a directory";
    }
    const auto before_destructor = ScopedTempDir::cleanup_failure_count();
    managed.reset();
    REQUIRE(ScopedTempDir::cleanup_failure_count() == before_destructor + 1);
    REQUIRE(std::filesystem::remove(parent.path()));
    std::filesystem::rename(parked, parent.path());
}
