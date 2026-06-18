/// @file test_thread_pool.cpp
/// @brief ThreadPool 的完整并发测试。

#include "openocean/concurrency/thread_pool.hpp"
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace openocean::concurrency;

TEST_CASE("ThreadPool: 构造与析构", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
    REQUIRE(pool.active_workers() > 0);
}

TEST_CASE("ThreadPool: 提交任务并获取结果", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
    auto future = pool.submit(TaskPriority::kNormal, [] {
        return 42;
    });
    REQUIRE(future.get() == 42);
}

TEST_CASE("ThreadPool: 多个任务并行执行", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 4});
    constexpr int kTasks = 100;
    std::vector<std::future<int>> futures;

    for (int i = 0; i < kTasks; ++i) {
        futures.push_back(pool.submit(TaskPriority::kNormal, [i] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return i * 2;
        }));
    }

    for (int i = 0; i < kTasks; ++i) {
        REQUIRE(futures[static_cast<std::size_t>(i)].get() == i * 2);
    }
}

TEST_CASE("ThreadPool: 任务优先级排序", "[thread_pool][priority]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 1});  // 单线程便于观察顺序
    std::vector<int> order;
    std::mutex mtx;
    std::atomic<bool> blocker_started{false};
    std::atomic<bool> release_blocker{false};

    auto blocker = pool.submit(TaskPriority::kNormal, [&] {
        blocker_started.store(true);
        while (!release_blocker.load()) {
            std::this_thread::yield();
        }
    });

    while (!blocker_started.load()) {
        std::this_thread::yield();
    }

    // worker 被占用时先提交低优先级，再提交高优先级，验证队列出队顺序。
    auto f1 = pool.submit(TaskPriority::kLow, [&] {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(1);
    });
    auto f2 = pool.submit(TaskPriority::kHigh, [&] {
        std::lock_guard<std::mutex> lk(mtx);
        order.push_back(2);
    });

    release_blocker.store(true);
    blocker.wait();
    f2.wait(); f1.wait();
    // 高优先级应先从等待队列出队；已运行任务不会被抢占。
    REQUIRE(order.size() == 2);
    REQUIRE(order[0] == 2);  // 高优先级先出队
    REQUIRE(order[1] == 1);
}

TEST_CASE("ThreadPool: submit_detached 无返回值任务", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
    std::atomic<int> count{0};

    bool ok = pool.submit_detached(TaskPriority::kNormal, [&] {
        count.fetch_add(1);
    });
    REQUIRE(ok);

    (void)pool.wait_idle();
    REQUIRE(count.load() == 1);
}

TEST_CASE("ThreadPool: request_stop 后拒绝新任务", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
    pool.request_stop();

    bool ok = pool.submit_detached(TaskPriority::kNormal, [] {});
    REQUIRE_FALSE(ok);
}

TEST_CASE("ThreadPool: 析构等待所有任务完成", "[thread_pool]") {
    std::atomic<int> counter{0};
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 4});
        for (int i = 0; i < 50; ++i) {
            (void)pool.submit_detached(TaskPriority::kNormal, [&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                counter.fetch_add(1);
            });
        }
    }  // 析构应等待
    REQUIRE(counter.load() == 50);
}

TEST_CASE("ThreadPool: 异常不传播到 worker 线程外", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
    std::atomic<bool> survived{false};

    (void)pool.submit_detached(TaskPriority::kNormal, [&] {
        survived.store(true);
        throw std::runtime_error("test exception");
    });

    (void)pool.wait_idle();
    REQUIRE(survived.load());

    // 线程池仍可接受新任务
    auto f = pool.submit(TaskPriority::kNormal, [] { return 99; });
    REQUIRE(f.get() == 99);
}

TEST_CASE("ThreadPool: stats 统计正确", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
    for (int i = 0; i < 20; ++i) {
        (void)pool.submit_detached(TaskPriority::kNormal, [] {});
    }
    (void)pool.wait_idle();
    auto s = pool.stats();
    REQUIRE(s.tasks_submitted == 20);
    REQUIRE(s.tasks_completed == 20);
    REQUIRE(s.tasks_failed == 0);
}

TEST_CASE("ThreadPool: 队列满拒绝任务", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{
        .num_workers = 1,
        .max_global_queue_size = 2
    });
    // 提交一个阻塞任务 → worker 被占用
    std::atomic<bool> running{false};
    std::atomic<bool> release{false};
    auto f = pool.submit(TaskPriority::kNormal, [&] {
        running.store(true);
        while (!release.load()) { std::this_thread::yield(); }
    });

    while (!running.load()) { std::this_thread::yield(); }

    // 填满队列
    bool ok1 = pool.submit_detached(TaskPriority::kNormal, [] {});
    bool ok2 = pool.submit_detached(TaskPriority::kNormal, [] {});
    REQUIRE(ok1);
    REQUIRE(ok2);
    // 队列满，拒绝
    bool ok3 = pool.submit_detached(TaskPriority::kNormal, [] {});
    REQUIRE_FALSE(ok3);

    release.store(true);
    f.wait();
}

TEST_CASE("ThreadPool: wait_idle 阻塞直到所有任务完成", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 4});
    std::atomic<int> count{0};

    for (int i = 0; i < 100; ++i) {
        (void)pool.submit_detached(TaskPriority::kNormal, [&] {
            count.fetch_add(1);
        });
    }
    (void)pool.wait_idle();
    REQUIRE(count.load() == 100);
}

TEST_CASE("ThreadPool: 大量小任务（压力测试）", "[thread_pool][.stress]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 4});
    constexpr int kTasks = 500;
    std::atomic<int> sum{0};

    for (int i = 0; i < kTasks; ++i) {
        (void)pool.submit_detached(TaskPriority::kNormal, [&, i] {
            sum.fetch_add(i);
        });
    }
    (void)pool.wait_idle();

    // sum of 0..499 = 499*500/2 = 124750
    REQUIRE(sum.load() == (kTasks - 1) * kTasks / 2);
}

TEST_CASE("ThreadPool: 0 worker 自动检测硬件并发", "[thread_pool]") {
    ThreadPool pool(ThreadPoolOptions{.num_workers = 0});
    REQUIRE(pool.active_workers() >= 1);
}
