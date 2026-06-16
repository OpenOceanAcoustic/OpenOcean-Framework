/// @file test_object_pool.cpp
/// @brief ObjectPool<T> 和 PooledPtr<T> 的单元测试。
///
/// 测试覆盖：
///   - 基本 acquire/release 循环
///   - PooledPtr 移动语义
///   - 容量限制
///   - 统计正确性
///   - Debug 边界行为

#include "openocean/memory/object_pool.hpp"
#include "openocean/memory/pool_policy.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <thread>
#include <vector>

using namespace openocean::memory;

// =============================================================================
// 辅助：用于测试的简单类型（带 reset 钩子的类）
// =============================================================================

namespace {

struct TestObject {
    int value = 0;
    bool reset_called = false;

    TestObject() = default;
    explicit TestObject(int v) : value(v) {}

    /// @brief reset 钩子：归还到池时被 ObjectPool 调用。
    void reset() noexcept {
        value = 0;
        reset_called = true;
    }
};

}  // namespace

// =============================================================================
// 基本 acquire/release
// =============================================================================

TEST_CASE("ObjectPool: 基本 acquire 和 release", "[object_pool]") {
    PoolPolicy policy;
    policy.max_capacity = 32;
    ObjectPool<TestObject> pool(policy);

    auto ptr = pool.acquire(42);
    REQUIRE(ptr);                         // 非空
    REQUIRE(ptr->value == 42);            // 构造参数传递正确
    REQUIRE(pool.stats().current_in_use == 1);

    ptr.reset();  // 手动归还
    REQUIRE(pool.stats().current_in_use == 0);
}

TEST_CASE("ObjectPool: PooledPtr 析构自动归还", "[object_pool]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 16});

    {
        auto ptr = pool.acquire(7);
        REQUIRE(pool.stats().current_in_use == 1);
    }  // ptr 析构 → 自动归还
    REQUIRE(pool.stats().current_in_use == 0);
}

// =============================================================================
// 复用验证
// =============================================================================

TEST_CASE("ObjectPool: 连续 acquire/release 复用对象", "[object_pool]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 16});

    // 第一次获取需要新建
    {
        auto p1 = pool.acquire(1);
        REQUIRE(pool.stats().pool_misses == 1);
    }

    // 第二次获取应复用
    {
        auto p2 = pool.acquire(2);
        REQUIRE(p2->value == 2);
        REQUIRE(pool.stats().pool_hits >= 1);
    }
}

// =============================================================================
// 容量限制
// =============================================================================

TEST_CASE("ObjectPool: 超过 max_capacity 时返回空指针", "[object_pool]") {
    PoolPolicy policy;
    policy.max_capacity   = 2;
    policy.allow_overflow = false;
    ObjectPool<TestObject> pool(policy);

    auto p1 = pool.acquire(1);
    auto p2 = pool.acquire(2);
    REQUIRE(p1);
    REQUIRE(p2);
    REQUIRE(pool.stats().current_in_use == 2);

    auto p3 = pool.acquire(3);  // 超出容量
    REQUIRE_FALSE(p3);            // 应返回空
    REQUIRE(pool.stats().overflow_count == 1);
}

TEST_CASE("ObjectPool: allow_overflow 时允许临时超限", "[object_pool]") {
    PoolPolicy policy;
    policy.max_capacity   = 2;
    policy.allow_overflow = true;
    ObjectPool<TestObject> pool(policy);

    auto p1 = pool.acquire(1);
    auto p2 = pool.acquire(2);
    auto p3 = pool.acquire(3);  // 超限但允许
    REQUIRE(p3);
    REQUIRE(pool.stats().current_in_use == 3);
}

// =============================================================================
// 统计
// =============================================================================

TEST_CASE("ObjectPool: stats 统计正确", "[object_pool]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 64});

    for (int i = 0; i < 100; ++i) {
        auto p = pool.acquire(i);
    }  // 每次析构自动归还

    auto s = pool.stats();
    REQUIRE(s.total_acquires == 100);
    REQUIRE(s.total_releases == 100);
    REQUIRE(s.current_in_use == 0);
    REQUIRE(s.peak_in_use >= 1);
    REQUIRE(s.hit_rate() >= 0.0);
}

// =============================================================================
// 压力测试
// =============================================================================

TEST_CASE("ObjectPool: 连续 acquire/release 10000 次", "[object_pool][.stress]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 256});

    for (int i = 0; i < 10000; ++i) {
        auto p = pool.acquire(i % 100);
        REQUIRE(p);
    }

    auto s = pool.stats();
    REQUIRE(s.total_acquires == 10000);
    REQUIRE(s.total_releases == 10000);
    REQUIRE(s.current_in_use == 0);
}

// =============================================================================
// PooledPtr 移动语义
// =============================================================================

TEST_CASE("PooledPtr: 移动构造后源指针置空", "[object_pool][pooled_ptr]") {
    ObjectPool<TestObject> pool;
    auto p1 = pool.acquire(10);
    TestObject* raw = p1.get();

    auto p2 = std::move(p1);
    REQUIRE_FALSE(p1);            // 源为空
    REQUIRE(p2);                  // 目标持有对象
    REQUIRE(p2.get() == raw);     // 同一裸指针
}

TEST_CASE("PooledPtr: 移动赋值自动归还原先持有的对象", "[object_pool][pooled_ptr]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 8});
    auto p1 = pool.acquire(1);
    REQUIRE(pool.stats().current_in_use == 1);

    auto p2 = pool.acquire(2);
    REQUIRE(pool.stats().current_in_use == 2);

    p2 = std::move(p1);  // p2 原先持有的对象应被归还
    REQUIRE(pool.stats().current_in_use == 1);
    REQUIRE_FALSE(p1);
}

// =============================================================================
// release() 边界处理
// =============================================================================

TEST_CASE("ObjectPool: release(nullptr) 安全忽略", "[object_pool]") {
    ObjectPool<TestObject> pool;
    pool.release(nullptr);  // 不应崩溃
    REQUIRE(pool.stats().current_in_use == 0);
}

// =============================================================================
// trim
// =============================================================================

TEST_CASE("ObjectPool: trim 裁剪空闲对象", "[object_pool]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 32});

    // 创建 10 个对象然后归还
    {
        std::vector<PooledPtr<TestObject>> ptrs;
        for (int i = 0; i < 10; ++i) {
            ptrs.push_back(pool.acquire(i));
        }
    }  // 全部归还，10 个空闲

    REQUIRE(pool.stats().current_idle >= 10);

    pool.trim(2);  // 裁剪到 2 个空闲
    REQUIRE(pool.stats().current_idle <= 2);
}

// =============================================================================
// 多线程安全性
// =============================================================================

TEST_CASE("ObjectPool: 多线程并发 acquire/release", "[object_pool][thread]") {
    ObjectPool<TestObject> pool(PoolPolicy{.max_capacity = 256});

    constexpr int kThreads = 4;
    constexpr int kIters   = 1000;

    auto worker = [&pool]() {
        for (int i = 0; i < kIters; ++i) {
            auto p = pool.acquire(i);
            REQUIRE(p);
            // 模拟短暂使用
            p->value += 1;
        }
    };

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back(worker);
    }
    for (auto& t : threads) {
        t.join();
    }

    auto s = pool.stats();
    REQUIRE(s.total_acquires == kThreads * kIters);
    REQUIRE(s.total_releases == kThreads * kIters);
    REQUIRE(s.current_in_use == 0);
}
