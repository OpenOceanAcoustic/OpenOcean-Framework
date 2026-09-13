/// @file test_arena.cpp
/// @brief Arena 线性分配器的完整单元测试。

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <thread>
#include <vector>

#include "openocean/memory/arena.hpp"

using namespace openocean::memory;

TEST_CASE("Arena: 默认构造", "[arena]") {
    Arena arena;
    REQUIRE(arena.used_bytes() == 0);
}

TEST_CASE("Arena: 基本分配", "[arena]") {
    Arena arena(4096);
    auto buf = arena.allocate(1024, 16);
    REQUIRE(buf.valid());
    REQUIRE(buf.size_bytes == 1024);
    REQUIRE(arena.used_bytes() == 1024);
}

TEST_CASE("Arena: 分配返回对齐指针", "[arena]") {
    Arena arena(4096);
    for (int i = 0; i < 10; ++i) {
        auto buf = arena.allocate(128, 64);
        REQUIRE(buf.valid());
        // 64 字节对齐
        auto addr = reinterpret_cast<std::uintptr_t>(buf.data);
        REQUIRE((addr & 63) == 0);
    }
}

TEST_CASE("Arena: 小分配累计使用量正确", "[arena]") {
    Arena arena(4096);
    auto b1 = arena.allocate(100, 8);
    auto b2 = arena.allocate(200, 8);
    auto b3 = arena.allocate(300, 8);
    REQUIRE(b1.valid());
    REQUIRE(b2.valid());
    REQUIRE(b3.valid());
    REQUIRE(arena.used_bytes() >= 600);
}

TEST_CASE("Arena: 分配超出 block_size 时自动扩展", "[arena]") {
    Arena arena(256);  // 很小的块
    auto b1 = arena.allocate(200, 8);
    auto b2 = arena.allocate(200, 8);  // 需要新块
    REQUIRE(b1.valid());
    REQUIRE(b2.valid());
    REQUIRE(b1.data != b2.data);  // 不同块
}

TEST_CASE("Arena: reset 后重用内存", "[arena]") {
    Arena arena(4096);
    auto b1 [[maybe_unused]] = arena.allocate(1024, 8);
    REQUIRE(arena.used_bytes() >= 1024);
    arena.reset();
    REQUIRE(arena.used_bytes() == 0);
    // 可以继续分配
    auto b2 = arena.allocate(2048, 8);
    REQUIRE(b2.valid());
}

TEST_CASE("Arena: 超大对象单独分配", "[arena]") {
    Arena arena(256);                    // block 很小
    auto buf = arena.allocate(1024, 8);  // 超出 block_size
    REQUIRE(buf.valid());
    REQUIRE(buf.size_bytes == 1024);
}

TEST_CASE("Arena: 非法对齐返回空", "[arena]") {
    Arena arena(4096);
    auto buf = arena.allocate(128, 3);  // 3 不是 2 的幂
    REQUIRE_FALSE(buf.valid());
}

TEST_CASE("Arena: 零字节分配返回空", "[arena]") {
    Arena arena(4096);
    auto buf = arena.allocate(0, 8);
    REQUIRE_FALSE(buf.valid());
}

TEST_CASE("Arena: 移动语义", "[arena]") {
    Arena a1(4096);
    auto b1 = a1.allocate(512, 8);
    REQUIRE(b1.valid());

    Arena a2 = std::move(a1);
    REQUIRE(a2.used_bytes() >= 512);
    // a1 不再使用（已移动）
}

TEST_CASE("Arena: 多线程并发分配", "[arena][thread]") {
    Arena arena(64 * 1024);
    constexpr int kThreads = 4;
    constexpr int kAllocs = 100;

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&arena]() {
            for (int i = 0; i < kAllocs; ++i) {
                auto buf = arena.allocate(64 + static_cast<std::size_t>(i % 16) * 8, 16);
                REQUIRE(buf.valid());
            }
        });
    }
    for (auto& t : threads) t.join();
    REQUIRE(arena.used_bytes() > 0);
}

TEST_CASE("Arena: stats 统计正确", "[arena]") {
    Arena arena(4096);
    for (int i = 0; i < 50; ++i) {
        (void)arena.allocate(64, 8);
    }
    auto s = arena.stats();
    REQUIRE(s.total_allocations == 50);
    REQUIRE(s.bytes_allocated > 0);
    REQUIRE(s.peak_bytes > 0);
}

TEST_CASE("Arena: 分配后可写入不越界", "[arena]") {
    Arena arena(4096);
    auto buf = arena.allocate(1024, 8);
    REQUIRE(buf.valid());
    // 写入测试
    std::memset(buf.data, 0xAB, buf.size_bytes);
    auto* bytes = static_cast<unsigned char*>(buf.data);
    REQUIRE(bytes[0] == 0xAB);
    REQUIRE(bytes[buf.size_bytes - 1] == 0xAB);
}

TEST_CASE("Arena: SIMD 对齐 (32字节)", "[arena]") {
    Arena arena(4096);
    auto buf = arena.allocate(256, 32);
    REQUIRE(buf.valid());
    auto addr = reinterpret_cast<std::uintptr_t>(buf.data);
    REQUIRE((addr & 31) == 0);
}

TEST_CASE("Arena: FFT 对齐 (16字节)", "[arena]") {
    Arena arena(4096);
    auto buf = arena.allocate(4096, 16);
    REQUIRE(buf.valid());
    auto addr = reinterpret_cast<std::uintptr_t>(buf.data);
    REQUIRE((addr & 15) == 0);
}
