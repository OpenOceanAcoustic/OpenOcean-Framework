/// @file test_cancellation_token.cpp
/// @brief CancellationToken 和 CancellationTokenSource 的完整测试。

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <thread>

#include "openocean/concurrency/cancellation_token.hpp"

using namespace openocean::concurrency;

TEST_CASE("CancellationToken: 默认未取消", "[cancellation]") {
    CancellationTokenSource src;
    auto token = src.token();
    REQUIRE_FALSE(token.is_cancelled());
    REQUIRE_FALSE(static_cast<bool>(token));
}

TEST_CASE("CancellationToken: cancel 后 is_cancelled 为 true", "[cancellation]") {
    CancellationTokenSource src;
    auto token = src.token();
    src.cancel();
    REQUIRE(token.is_cancelled());
    REQUIRE(static_cast<bool>(token));
}

TEST_CASE("CancellationToken: cancel 幂等", "[cancellation]") {
    CancellationTokenSource src;
    src.cancel();
    src.cancel();  // 第二次调用安全
    src.cancel();
    REQUIRE(src.is_cancelled());
}

TEST_CASE("CancellationToken: 多 token 同时被取消", "[cancellation]") {
    CancellationTokenSource src;
    auto t1 = src.token();
    auto t2 = src.token();
    auto t3 = src.token();
    REQUIRE_FALSE(t1.is_cancelled());
    src.cancel();
    REQUIRE(t1.is_cancelled());
    REQUIRE(t2.is_cancelled());
    REQUIRE(t3.is_cancelled());
}

TEST_CASE("CancellationToken: 移动后源失效", "[cancellation]") {
    CancellationTokenSource src1;
    auto token = src1.token();
    CancellationTokenSource src2 = std::move(src1);
    // src2 控制相同的取消状态
    src2.cancel();
    REQUIRE(token.is_cancelled());
}

TEST_CASE("CancellationToken: 线程间传播", "[cancellation][thread]") {
    CancellationTokenSource src;
    auto token = src.token();

    std::atomic<bool> detected{false};
    std::thread worker([&] {
        while (!token.is_cancelled()) {
            std::this_thread::yield();
        }
        detected.store(true);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    src.cancel();
    worker.join();
    REQUIRE(detected.load());
}

TEST_CASE("CancellationToken: 默认构造的 token 不共享状态", "[cancellation]") {
    CancellationToken t1;  // 默认构造
    CancellationToken t2;
    // 两者不共享取消源，各自独立
    REQUIRE_FALSE(t1.is_cancelled());
    REQUIRE_FALSE(t2.is_cancelled());
}
