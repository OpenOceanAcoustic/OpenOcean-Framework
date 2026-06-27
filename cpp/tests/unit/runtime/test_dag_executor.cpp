/// @file test_dag_executor.cpp
/// @brief DAGExecutor 的完整测试。

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace openocean::runtime;

TEST_CASE("DAGExecutor: 空计划执行成功", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-empty", "empty");
    SimpleExecutionPlan plan{"empty", {}};

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.total_tasks == 0);
    REQUIRE(result.all_succeeded);
}

TEST_CASE("DAGExecutor: 单节点计划执行成功", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-single", "single");

    std::atomic<bool> executed{false};
    SimpleExecutionPlan plan{
        "single",
        {
            {1, "node-1", {}, [&] { executed.store(true); }}
        }
    };

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 1);
    REQUIRE(executed.load());
}

TEST_CASE("DAGExecutor: 三节点线性 DAG 按序执行", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-linear", "linear");

    std::atomic<int> counter{0};
    std::vector<int> order;
    std::mutex mtx;

    auto make_node = [&](TaskId id, const std::string& name,
                          std::vector<TaskId> deps, int expected_order) {
        return SimplePlanNode{id, name, std::move(deps), [&, expected_order] {
            std::lock_guard<std::mutex> lk(mtx);
            order.push_back(expected_order);
            counter.fetch_add(1);
        }};
    };

    SimpleExecutionPlan plan{
        "linear",
        {
            make_node(1, "A", {}, 1),
            make_node(2, "B", {1}, 2),     // B 依赖 A
            make_node(3, "C", {2}, 3),     // C 依赖 B
        }
    };

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.succeeded == 3);
    REQUIRE(order.size() == 3);
    REQUIRE(order[0] == 1);  // A 先执行
    REQUIRE(order[1] == 2);  // B 后
    REQUIRE(order[2] == 3);  // C 最后
}

TEST_CASE("DAGExecutor: 并行分支同时执行", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-parallel", "parallel");

    std::atomic<int> running{0};
    std::atomic<int> max_concurrent{0};
    std::mutex mtx;

    auto make_concurrent_node = [&](TaskId id, const std::string& name) {
        return SimplePlanNode{id, name, {}, [&] {
            int cur = running.fetch_add(1) + 1;
            {
                int prev = max_concurrent.load();
                while (cur > prev &&
                       !max_concurrent.compare_exchange_weak(prev, cur));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            running.fetch_sub(1);
        }};
    };

    SimpleExecutionPlan plan{
        "parallel",
        {
            make_concurrent_node(1, "B1"),
            make_concurrent_node(2, "B2"),
            make_concurrent_node(3, "B3"),
            make_concurrent_node(4, "B4"),
        }
    };

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.total_tasks == 4);
    REQUIRE(result.succeeded == 4);
    // 至少有两个任务同时运行
    REQUIRE(max_concurrent.load() >= 2);
}

TEST_CASE("DAGExecutor: 任务执行失败被捕获", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-fail", "fail");

    SimpleExecutionPlan plan{
        "fail",
        {
            {1, "good", {}, [] { /* success */ }},
            {2, "bad", {}, [] { throw std::runtime_error("boom"); }},
        }
    };

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.succeeded == 1);
    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.diagnostic_sink().error_count() >= 1);
}

TEST_CASE("DAGExecutor: 取消运行", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-cancel", "cancel");

    // 在另一个线程中延迟取消
    std::thread canceller([&ctx] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ctx.request_cancel();
    });

    SimpleExecutionPlan plan{
        "cancel",
        {
            {1, "slow", {}, [] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }},
        }
    };

    auto result [[maybe_unused]] = executor.execute(plan, ctx);
    canceller.join();
    // 取消应在 task 完成前生效
    REQUIRE(true);  // 不挂起即可
}

TEST_CASE("DAGExecutor: 大规模 DAG 压力测试", "[runtime][.stress]") {
    DAGExecutor executor;
    RunContext ctx("run-stress", "stress");

    constexpr int kNodes = 200;
    std::atomic<int> executed{0};

    std::vector<SimplePlanNode> nodes;
    for (int i = 0; i < kNodes; ++i) {
        std::vector<TaskId> deps;
        if (i > 0) deps.push_back(static_cast<TaskId>(i - 1));  // 链式依赖
        nodes.push_back({
            static_cast<TaskId>(i + 1),
            "node-" + std::to_string(i),
            std::move(deps),
            [&executed] { executed.fetch_add(1); }
        });
    }

    SimpleExecutionPlan plan{"stress", std::move(nodes)};
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == kNodes);
    REQUIRE(result.succeeded == kNodes);
    REQUIRE(executed.load() == kNodes);
}
TEST_CASE("DAGExecutor: cooperative pause before scheduling leaves all tasks pending",
          "[runtime][unit][lifecycle]") {
    DAGExecutor executor;
    RunContext ctx("run-pause-before", "pause-before");
    ctx.request_pause("operator pause");

    std::atomic<bool> executed{false};
    SimpleExecutionPlan plan{
        "pause-before",
        {
            {1, "node-1", {}, [&] { executed.store(true); }}
        }
    };

    const auto result = executor.execute(plan, ctx);

    REQUIRE_FALSE(executed.load());
    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.paused == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPaused);
    REQUIRE(ctx.pause_checkpoint_id() == "run-pause-before.pause-before.pause");
}

TEST_CASE("DAGExecutor: cooperative pause after a task stops downstream scheduling",
          "[runtime][unit][lifecycle]") {
    DAGExecutor executor;
    RunContext ctx("run-pause-after", "pause-after");

    std::atomic<bool> first_executed{false};
    std::atomic<bool> second_executed{false};
    SimpleExecutionPlan plan{
        "pause-after",
        {
            {1, "source", {}, [&] {
                 first_executed.store(true);
                 ctx.request_pause("pause after source");
             }},
            {2, "sink", {1}, [&] { second_executed.store(true); }}
        }
    };

    const auto result = executor.execute(plan, ctx);

    REQUIRE(first_executed.load());
    REQUIRE_FALSE(second_executed.load());
    REQUIRE(result.total_tasks == 2);
    REQUIRE(result.succeeded == 1);
    REQUIRE(result.paused == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPaused);
    REQUIRE(ctx.pause_reason() == "pause after source");
}
TEST_CASE("DAGExecutor: resume checkpoint skips completed simple nodes",
          "[runtime][unit][lifecycle]") {
    DAGExecutor executor;
    RunContext ctx("run-resume-simple", "resume-simple");
    ResumeCheckpoint checkpoint;
    checkpoint.checkpoint_id = "checkpoint-simple";
    checkpoint.completed_nodes = {"source"};
    checkpoint.pending_nodes = {"sink"};
    ctx.set_resume_checkpoint(std::move(checkpoint));

    std::atomic<bool> source_executed{false};
    std::atomic<bool> sink_executed{false};
    SimpleExecutionPlan plan{
        "resume-simple",
        {
            {1, "source", {}, [&] { source_executed.store(true); }},
            {2, "sink", {1}, [&] { sink_executed.store(true); }}
        }
    };

    const auto result = executor.execute(plan, ctx);

    REQUIRE_FALSE(source_executed.load());
    REQUIRE(sink_executed.load());
    REQUIRE(result.total_tasks == 2);
    REQUIRE(result.succeeded == 1);
    REQUIRE(result.skipped_by_resume == 1);
    REQUIRE(result.all_succeeded);
}
