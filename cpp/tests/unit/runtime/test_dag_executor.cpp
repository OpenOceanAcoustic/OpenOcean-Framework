#include "openocean/concurrency/thread_pool.hpp"
/// @file test_dag_executor.cpp
/// @brief DAGExecutor 的完整测试。

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "../../../src/runtime/runtime_presentation.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/trace/trace_recorder.hpp"

using namespace openocean;
using namespace openocean::runtime;

namespace {

struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
               ("openocean_dag_executor_" + std::to_string(stamp));
        std::filesystem::create_directories(root);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::filesystem::path root;
};

RunContext::DataPayload payload(std::string text) {
    return RunContext::DataPayload(text.begin(), text.end());
}

void append_u64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFFU));
    }
}

void append_blob(std::vector<std::uint8_t>& out, std::string_view text) {
    append_u64(out, static_cast<std::uint64_t>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

void append_blob(std::vector<std::uint8_t>& out, const RunContext::DataPayload& data) {
    append_u64(out, static_cast<std::uint64_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}

std::vector<std::uint8_t> cache_payload_header(std::uint64_t output_count) {
    std::vector<std::uint8_t> bytes{'O', 'O', 'N', '1'};
    append_u64(bytes, output_count);
    return bytes;
}

void append_cache_output(std::vector<std::uint8_t>& bytes, std::string_view pin_id,
                         std::string_view schema_id, std::uint64_t contract_version,
                         std::string_view type_id, const RunContext::DataPayload& data) {
    append_blob(bytes, pin_id);
    append_blob(bytes, schema_id);
    append_u64(bytes, contract_version);
    append_blob(bytes, type_id);
    append_blob(bytes, data);
}

cache::CacheEntry runtime_cache_entry(std::vector<std::uint8_t> data,
                                      std::uint32_t schema_version = 2) {
    cache::CacheEntry entry;
    entry.content_type = "application/vnd.openocean.runtime-node-cache.v1";
    entry.schema_version = schema_version;
    entry.data = std::move(data);
    return entry;
}

compiler::PlanPinContract data_pin(std::string pin_id = "output") {
    compiler::PlanPinContract pin;
    pin.pin_id = std::move(pin_id);
    pin.schema_id = "MockSchema";
    pin.type_id = "mock.type";
    pin.contract_version = 1;
    return pin;
}

compiler::ExecutionPlan one_node_plan(std::string node_id = "node", bool declare_output = true) {
    compiler::PlanNode node;
    node.node_id = std::move(node_id);
    node.manifest_node_id = "MockNode";
    node.plugin_id = "openocean.mock";
    node.plugin_version = "1.0.0";
    node.abi_version = "stable-1";
    node.contract_version = 1;
    node.adapter_id = "mock-adapter@1";
    if (declare_output) node.outputs.push_back(data_pin());

    compiler::ExecutionPlan plan;
    plan.id = "one_node_plan";
    plan.graph_id = "one_node_graph";
    plan.version = 1;
    plan.nodes.push_back(node);
    plan.topological_order.push_back(node.node_id);
    return plan;
}

bool has_diagnostic_code(const std::vector<diagnostics::Diagnostic>& diagnostics,
                         std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

}  // namespace

TEST_CASE("NodeExecutorRegistry isolates identical manifest ids by plugin version",
          "[runtime][executor_registry][plugin]") {
    NodeExecutorRegistry registry;
    compiler::PlanNode first;
    first.plugin_id = "openocean.test.first";
    first.plugin_version = "1.0.0";
    first.manifest_node_id = "Shared.Node";
    compiler::PlanNode second = first;
    second.plugin_id = "openocean.test.second";

    REQUIRE(registry.register_executor(node_executor_key(first),
                                       [](const compiler::PlanNode&, RunContext&) {}));
    REQUIRE(registry.register_executor(node_executor_key(second),
                                       [](const compiler::PlanNode&, RunContext&) {}));
    CHECK(registry.find_executor(first) != nullptr);
    CHECK(registry.find_executor(second) != nullptr);
    CHECK(node_executor_key(first) != node_executor_key(second));
}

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
    SimpleExecutionPlan plan{"single", {{1, "node-1", {}, [&] { executed.store(true); }}}};

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 1);
    REQUIRE(executed.load());
}

TEST_CASE("DAGExecutor traces scheduler state changes instead of polling heartbeats",
          "[runtime][trace][performance]") {
    TempDir directory;
    trace::TraceSessionConfig config;
    config.output_path = directory.root / "scheduler.ootrace";

    DAGExecutor executor;
    RunContext ctx("run-scheduler-trace", "scheduler-trace");
    ctx.set_trace_recorder(std::make_shared<trace::TraceRecorder>(config));
    SimpleExecutionPlan plan{
        "scheduler-trace",
        {{1, "slow-node", {}, [] { std::this_thread::sleep_for(std::chrono::milliseconds(55)); }}},
    };

    REQUIRE(executor.execute(plan, ctx).all_succeeded);
    REQUIRE(ctx.finalize_trace().ok());
    const auto artifact = trace::read_trace_artifact(config.output_path);
    REQUIRE(artifact.ok());
    const auto scheduler_events = std::count_if(
        artifact.value().events.begin(), artifact.value().events.end(),
        [](const auto& event) { return event.name == "scheduler.ready_batch"; });
    CHECK(scheduler_events == 2);
}

TEST_CASE("DAGExecutor: 三节点线性 DAG 按序执行", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-linear", "linear");

    std::atomic<int> counter{0};
    std::vector<int> order;
    std::mutex mtx;

    auto make_node = [&](TaskId id, const std::string& name, std::vector<TaskId> deps,
                         int expected_order) {
        return SimplePlanNode{id, name, std::move(deps), [&, expected_order] {
                                  std::lock_guard<std::mutex> lk(mtx);
                                  order.push_back(expected_order);
                                  counter.fetch_add(1);
                              }};
    };

    SimpleExecutionPlan plan{"linear",
                             {
                                 make_node(1, "A", {}, 1), make_node(2, "B", {1}, 2),  // B 依赖 A
                                 make_node(3, "C", {2}, 3),                            // C 依赖 B
                             }};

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

    // Exercise a declared two-worker pool even on single-core CI hosts. The
    // rendezvous proves overlap; a broken serial scheduler exits at the deadline
    // instead of hanging the test or depending on a short scheduling window.
    concurrency::ThreadPoolOptions options;
    options.num_workers = 2;
    concurrency::ThreadPool pool(options);
    ctx.set_thread_pool(&pool);
    std::mutex mutex;
    std::condition_variable rendezvous;
    int running = 0;
    bool overlapped = false;
    bool timed_out = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

    auto make_concurrent_node = [&](TaskId id, const std::string& name) {
        return SimplePlanNode{
            id, name, {}, [&] {
                std::unique_lock lock(mutex);
                ++running;
                overlapped = overlapped || running >= 2;
                rendezvous.notify_all();
                if (!rendezvous.wait_until(lock, deadline, [&] { return overlapped; }))
                    timed_out = true;
                --running;
            }};
    };

    SimpleExecutionPlan plan{"parallel",
                             {
                                 make_concurrent_node(1, "B1"),
                                 make_concurrent_node(2, "B2"),
                                 make_concurrent_node(3, "B3"),
                                 make_concurrent_node(4, "B4"),
                             }};

    auto result = executor.execute(plan, ctx);
    REQUIRE(result.total_tasks == 4);
    REQUIRE(result.succeeded == 4);
    // 至少有两个任务同时运行
    REQUIRE_FALSE(timed_out);
    REQUIRE(overlapped);
}

TEST_CASE("DAGExecutor: 任务执行失败被捕获", "[runtime]") {
    DAGExecutor executor;
    RunContext ctx("run-fail", "fail");

    SimpleExecutionPlan plan{"fail",
                             {
                                 {1, "good", {}, [] { /* success */ }},
                                 {2, "bad", {}, [] { throw std::runtime_error("boom"); }},
                             }};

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
            {1, "slow", {}, [] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); }},
        }};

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
        nodes.push_back({static_cast<TaskId>(i + 1), "node-" + std::to_string(i), std::move(deps),
                         [&executed] { executed.fetch_add(1); }});
    }

    SimpleExecutionPlan plan{"stress", std::move(nodes)};
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == kNodes);
    REQUIRE(result.succeeded == kNodes);
    REQUIRE(executed.load() == kNodes);
}

TEST_CASE("DAGExecutor: ExecutionPlan cache hit restores output without executor",
          "[runtime][unit][cache][provenance]") {
    TempDir temp;
    cache::FileCacheStore store((temp.root / "cache").string());
    auto plan = one_node_plan();

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("MockNode", [](const compiler::PlanNode& node,
                                                      RunContext& ctx) {
        ctx.put_data(node.node_id, "output", "MockSchema", "mock.type", payload(R"({"value":1})"));
        ctx.set_node_provenance_attribute(node.node_id, "mock.provenance", "written");
    }));

    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    RunContext first_ctx("run-cache-write", "cache");
    first_ctx.set_cache_store(&store);
    const auto first = executor.execute(plan, first_ctx);
    REQUIRE(first.all_succeeded);
    REQUIRE(first_ctx.cache_key_for_node("node").has_value());

    DAGExecutor cache_only_executor;
    RunContext second_ctx("run-cache-hit", "cache");
    second_ctx.set_cache_store(&store);
    const auto second = cache_only_executor.execute(plan, second_ctx);

    REQUIRE(second.all_succeeded);
    REQUIRE(second.skipped_by_cache == 1);
    REQUIRE(second_ctx.has_data("node", "output", "MockSchema", "mock.type"));
    REQUIRE(second_ctx.node_provenance_attributes("node").at("mock.provenance") == "written");
}

TEST_CASE("DAGExecutor: corrupt runtime cache entries are diagnosed and recomputed",
          "[runtime][unit][cache][defensive]") {
    TempDir temp;
    cache::FileCacheStore store((temp.root / "cache").string());
    auto plan = one_node_plan();

    std::atomic<int> executed{0};
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("MockNode", [&](const compiler::PlanNode& node,
                                                       RunContext& ctx) {
        executed.fetch_add(1);
        ctx.put_data(node.node_id, "output", "MockSchema", "mock.type", payload(R"({"value":2})"));
    }));

    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    RunContext first_ctx("run-cache-seed", "cache");
    first_ctx.set_cache_store(&store);
    REQUIRE(executor.execute(plan, first_ctx).all_succeeded);
    const auto key = first_ctx.cache_key_for_node("node");
    REQUIRE(key.has_value());

    SECTION("content type mismatch") {
        cache::CacheEntry corrupt;
        corrupt.content_type = "application/octet-stream";
        corrupt.schema_version = 2;
        corrupt.data = {'O', 'O', 'N', '1'};
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-content", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("magic mismatch") {
        cache::CacheEntry corrupt;
        corrupt.content_type = "application/vnd.openocean.runtime-node-cache.v1";
        corrupt.schema_version = 2;
        corrupt.data = {'B', 'A', 'D', '!'};
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-magic", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("schema version mismatch") {
        auto corrupt = runtime_cache_entry(cache_payload_header(1), 99);
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-schema", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("truncated output count") {
        cache::CacheEntry corrupt;
        corrupt.content_type = "application/vnd.openocean.runtime-node-cache.v1";
        corrupt.schema_version = 2;
        corrupt.data = {'O', 'O', 'N', '1'};
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-truncated-count", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("output count mismatch") {
        auto corrupt = runtime_cache_entry(cache_payload_header(2));
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-output-count", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("output record truncated") {
        auto bytes = cache_payload_header(1);
        append_blob(bytes, "output");
        auto corrupt = runtime_cache_entry(std::move(bytes));
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-output-record", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("output contract mismatch") {
        auto bytes = cache_payload_header(1);
        append_cache_output(bytes, "wrong_output", "MockSchema", 1, "mock.type", payload("cached"));
        append_u64(bytes, 0);
        auto corrupt = runtime_cache_entry(std::move(bytes));
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-output-contract", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("provenance attributes truncated") {
        auto bytes = cache_payload_header(1);
        append_cache_output(bytes, "output", "MockSchema", 1, "mock.type", payload("cached"));
        append_u64(bytes, 1);
        auto corrupt = runtime_cache_entry(std::move(bytes));
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-attr-truncated", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("provenance attribute empty key") {
        auto bytes = cache_payload_header(1);
        append_cache_output(bytes, "output", "MockSchema", 1, "mock.type", payload("cached"));
        append_u64(bytes, 1);
        append_blob(bytes, "");
        append_blob(bytes, "value");
        auto corrupt = runtime_cache_entry(std::move(bytes));
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-attr-empty", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("trailing bytes") {
        auto bytes = cache_payload_header(1);
        append_cache_output(bytes, "output", "MockSchema", 1, "mock.type", payload("cached"));
        append_u64(bytes, 0);
        bytes.push_back(0xAA);
        auto corrupt = runtime_cache_entry(std::move(bytes));
        REQUIRE(store.put(*key, corrupt).ok());

        RunContext ctx("run-cache-corrupt-trailing", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 0);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(),
                                    "OO-RUNTIME-CACHE-RESTORE-001"));
    }

    SECTION("legacy schema version one restores payload without attributes") {
        auto bytes = cache_payload_header(1);
        append_cache_output(bytes, "output", "MockSchema", 1, "mock.type", payload("legacy"));
        auto legacy = runtime_cache_entry(std::move(bytes), 1);
        REQUIRE(store.put(*key, legacy).ok());

        RunContext ctx("run-cache-legacy-hit", "cache");
        ctx.set_cache_store(&store);
        const auto result = executor.execute(plan, ctx);

        REQUIRE(result.all_succeeded);
        REQUIRE(result.skipped_by_cache == 1);
        REQUIRE(ctx.get_data("node", "output", "MockSchema", "mock.type") == payload("legacy"));
    }
}

TEST_CASE("DAGExecutor: cache packaging warns when executor omits declared output",
          "[runtime][unit][cache][defensive]") {
    TempDir temp;
    cache::FileCacheStore store((temp.root / "cache").string());
    auto plan = one_node_plan();

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("MockNode", [](const compiler::PlanNode&, RunContext&) {}));

    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    RunContext ctx("run-cache-incomplete-output", "cache");
    ctx.set_cache_store(&store);
    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-RUNTIME-CACHE-PACK-001"));
}

TEST_CASE("DAGExecutor: missing ExecutionPlan executor fails with structured diagnostic",
          "[runtime][unit][defensive]") {
    DAGExecutor executor;
    RunContext ctx("run-missing-executor", "runtime");
    const auto result = executor.execute(one_node_plan(), ctx);

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-RUNTIME-EXECUTOR-001"));
}

TEST_CASE("DAGExecutor: cooperative pause before scheduling leaves all tasks pending",
          "[runtime][unit][lifecycle]") {
    DAGExecutor executor;
    RunContext ctx("run-pause-before", "pause-before");
    ctx.request_pause("operator pause");

    std::atomic<bool> executed{false};
    SimpleExecutionPlan plan{"pause-before", {{1, "node-1", {}, [&] { executed.store(true); }}}};

    const auto result = executor.execute(plan, ctx);

    REQUIRE_FALSE(executed.load());
    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.paused == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPaused);
    REQUIRE(ctx.pause_checkpoint_id() == "run-pause-before.pause-before.pause");
}

TEST_CASE("DAGExecutor: debugger pauses before node without terminating the run",
          "[runtime][debug]") {
    auto plan = one_node_plan("debug-node", false);
    NodeExecutorRegistry registry;
    std::atomic<bool> executed{false};
    REQUIRE(
        registry.register_executor("MockNode", [&](const auto&, auto&) { executed.store(true); }));
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-dag";
    config.run_id = "run-debug-dag";
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id = "before";
    breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.node_id = "debug-node";
    config.breakpoints.push_back(std::move(breakpoint));
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    REQUIRE(controller.value()->start().ok());
    RunContext context(config.run_id, "debug-dag");
    context.set_debug_controller(controller.value());
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    std::optional<ExecutionResult> result;
    std::jthread worker([&] { result = executor.execute(plan, context); });
    for (int i = 0;
         i < 200 && controller.value()->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(controller.value()->status().state == debug::DebugSessionState::kPaused);
    CHECK_FALSE(executed.load());
    REQUIRE(controller.value()->continue_execution().ok());
    worker.join();
    REQUIRE(result.has_value());
    CHECK(result->all_succeeded);
    CHECK(executed.load());
}

TEST_CASE("DAGExecutor: cooperative pause after a task stops downstream scheduling",
          "[runtime][unit][lifecycle]") {
    DAGExecutor executor;
    RunContext ctx("run-pause-after", "pause-after");

    std::atomic<bool> first_executed{false};
    std::atomic<bool> second_executed{false};
    SimpleExecutionPlan plan{"pause-after",
                             {{1,
                               "source",
                               {},
                               [&] {
                                   first_executed.store(true);
                                   ctx.request_pause("pause after source");
                               }},
                              {2, "sink", {1}, [&] { second_executed.store(true); }}}};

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
    SimpleExecutionPlan plan{"resume-simple",
                             {{1, "source", {}, [&] { source_executed.store(true); }},
                              {2, "sink", {1}, [&] { sink_executed.store(true); }}}};

    const auto result = executor.execute(plan, ctx);

    REQUIRE_FALSE(source_executed.load());
    REQUIRE(sink_executed.load());
    REQUIRE(result.total_tasks == 2);
    REQUIRE(result.succeeded == 1);
    REQUIRE(result.skipped_by_resume == 1);
    REQUIRE(result.all_succeeded);
}

TEST_CASE("DAGExecutor keeps blocking plugin work off the computation worker",
          "[runtime][concurrency]") {
    auto plan = one_node_plan("waiting", false);
    auto compute = plan.nodes.front();
    compute.node_id = "compute";
    compute.manifest_node_id = "Compute";
    plan.nodes.push_back(compute);
    plan.topological_order.push_back(compute.node_id);
    concurrency::ThreadPoolOptions options;
    options.num_workers = 1;
    options.num_io_workers = 1;
    concurrency::ThreadPool pool(options);
    RunContext context("io-isolation", "io-isolation");
    context.set_thread_pool(&pool);
    NodeExecutorRegistry registry;
    std::atomic<bool> computed{false};
    std::atomic<bool> advanced{false};
    std::atomic<bool> waiting{false};
    REQUIRE(registry.register_executor(
        "MockNode",
        [&](const auto&, auto&) {
            waiting.store(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!computed.load() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            advanced.store(computed.load());
        },
        concurrency::TaskKind::kIoBound));
    REQUIRE(registry.register_executor("Compute", [&](const auto&, auto&) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!waiting.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        computed.store(waiting.load());
    }));
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    const auto result = executor.execute(plan, context);
    REQUIRE(result.all_succeeded);
    REQUIRE(advanced.load());
}

TEST_CASE("Scalar grid previews persist only declared bounded outputs",
          "[runtime][snapshot][presentation]") {
    TempDir directory;
    const auto snapshot = directory.root / "run.snapshot.json";
    auto grid = nlohmann::json::parse(R"({"format":"openocean.scalar-grid.v1",
        "x":{"label":"sample","unit":"m","values":[0,10]},
        "y":{"label":"depth","unit":"m","values":[5]},
        "values":[1,2],"valid":[true,false],
        "value":{"label":"measurement","unit":"dB","reference":"explicit"}})");
    const auto bytes = grid.dump();
    auto stored = detail::persist_scalar_grid_preview(payload(bytes), snapshot);
    REQUIRE(stored.ok());
    REQUIRE(stored.value().has_value());
    const std::string prefix = "openocean-preview://sha256/";
    REQUIRE(stored.value()->starts_with(prefix));
    const auto file = directory.root / "run.snapshot.json.previews" /
                      (stored.value()->substr(prefix.size()) + ".json");
    std::ifstream input(file);
    const std::string actual((std::istreambuf_iterator<char>(input)), {});
    REQUIRE(actual == bytes);
    const auto raw = detail::persist_scalar_grid_preview(payload(R"({"values":[1]})"), snapshot);
    REQUIRE(raw.ok());
    REQUIRE_FALSE(raw.value().has_value());
    grid["valid"] = nlohmann::json::array({true});
    REQUIRE_FALSE(detail::persist_scalar_grid_preview(payload(grid.dump()), snapshot).ok());
    grid["valid"] = nlohmann::json::array({true, false});
    grid["x"]["values"] = nlohmann::json::array({0, 0});
    REQUIRE_FALSE(detail::persist_scalar_grid_preview(payload(grid.dump()), snapshot).ok());
    for (const auto [nx, ny] : {std::pair{501, 301}, std::pair{513, 513}}) {
        grid["x"]["values"] = nlohmann::json::array();
        grid["y"]["values"] = nlohmann::json::array();
        for (int i = 0; i < nx; ++i) grid["x"]["values"].push_back(i);
        for (int i = 0; i < ny; ++i) grid["y"]["values"].push_back(i);
        grid["values"] = std::vector<double>(static_cast<std::size_t>(nx * ny), 42.);
        grid["valid"] = std::vector<bool>(static_cast<std::size_t>(nx * ny), true);
        grid["valid"][1] = false;
        auto large = detail::persist_scalar_grid_preview(payload(grid.dump()), snapshot);
        if (nx == 501) {
            REQUIRE(large.ok());
            REQUIRE(large.value().has_value());
            std::ifstream saved(directory.root / "run.snapshot.json.previews" /
                                (large.value()->substr(prefix.size()) + ".json"));
            const auto recovered = nlohmann::json::parse(saved);
            REQUIRE(recovered == grid);
        } else {
            REQUIRE_FALSE(large.ok());
        }
    }
}

TEST_CASE("Scalar grid publication errors retain failure instead of advertising an artifact",
          "[runtime][snapshot][presentation]") {
    TempDir directory;
    const auto blocked = directory.root / "blocked.snapshot.json.previews";
    {
        std::ofstream file(blocked);
        file << "occupied by a file";
    }
    const auto value = payload(R"({"format":"openocean.scalar-grid.v1",
        "x":{"label":"x","unit":"m","values":[0]},
        "y":{"label":"y","unit":"m","values":[0]},
        "values":[1],"valid":[true],"value":{"label":"v","unit":"1","reference":"none"}})");
    REQUIRE_FALSE(
        detail::persist_scalar_grid_preview(value, directory.root / "blocked.snapshot.json").ok());
}

TEST_CASE("Preview discovery cannot promote ambiguous or deeply nested JSON",
          "[runtime][snapshot][presentation]") {
    TempDir directory;
    const auto snapshot = directory.root / "run.snapshot.json";
    const std::vector<std::string> rejected = {
        std::string(10000, '[') + "0" + std::string(10000, ']'),
        R"({"format":"other","format":"openocean.scalar-grid.v1"})",
        R"({"format":"openocean.scalar-grid.v1","x":{"values":[0],"values":[1]}})",
        std::string("\0\xff", 2),
    };
    for (const auto& bytes : rejected) {
        auto result = detail::persist_scalar_grid_preview(payload(bytes), snapshot);
        REQUIRE(result.ok());
        REQUIRE_FALSE(result.value().has_value());
    }
    REQUIRE_FALSE(std::filesystem::exists(directory.root / "run.snapshot.json.previews"));
}

TEST_CASE("Executor registry uses the full typed tuple including delimiter-bearing identifiers",
          "[runtime][structured]") {
    using namespace openocean::runtime;
    NodeExecutorRegistry registry;
    auto first = ExecutorKey::qualified("a@b", "c", "n::x");
    auto second = ExecutorKey::qualified("a", "b@c", "n::x");
    REQUIRE(first != second);
    REQUIRE(registry.register_executor(first, [](const auto&, auto&) {}));
    REQUIRE(registry.register_executor(second, [](const auto&, auto&) {}));
    CHECK(registry.size() == 2);
    CHECK(registry.find_executor(first) != registry.find_executor(second));
}

TEST_CASE("Executor registry rejects invalid legacy names without invoking callbacks",
          "[runtime][structured]") {
    NodeExecutorRegistry registry;
    const NodeExecutor executor = [](const auto&, auto&) {};
    const std::string invalid_name("bad\0node", 8);
    REQUIRE_FALSE(registry.register_executor("", executor));
    REQUIRE_FALSE(registry.register_executor(invalid_name, executor));
    REQUIRE(registry.register_executor("valid::node", executor));
    CHECK(registry.find_executor(std::string_view{}) == nullptr);
    CHECK(registry.find_executor(std::string_view(invalid_name)) == nullptr);
    CHECK(registry.find_executor("valid::node") != nullptr);
    compiler::PlanNode invalid;
    CHECK(registry.find_executor(invalid) == nullptr);
    CHECK(registry.task_kind(invalid) == concurrency::TaskKind::kCpuBound);
    invalid.manifest_node_id = "valid::node";
    invalid.plugin_id = invalid_name;
    invalid.plugin_version = "1.0.0";
    CHECK(registry.find_executor(invalid) == nullptr);
    CHECK(registry.task_kind(invalid) == concurrency::TaskKind::kCpuBound);
    ExecutorKey partial;
    partial.plugin_id = contracts::PluginId("plugin");
    partial.manifest_node_id = contracts::ManifestNodeId("valid::node");
    CHECK_FALSE(registry.register_executor(partial, executor));
    CHECK(registry.find_executor(partial) == nullptr);
    CHECK(registry.size() == 1);
    ContractAdapterExecutorRegistry adapters;
    const ContractAdapterExecutor adapter = [](const auto&, auto&) { return Status::Ok(); };
    CHECK_FALSE(adapters.register_executor(invalid_name, adapter));
    CHECK_FALSE(adapters.register_executor("", adapter));
    CHECK(adapters.find_executor(invalid_name) == nullptr);
    REQUIRE(adapters.register_executor("valid.adapter", adapter));
    CHECK(adapters.find_executor("valid.adapter") != nullptr);
}

TEST_CASE("DAG failed or cancelled activation cannot publish legacy outputs",
          "[runtime][performance][defensive]") {
    bool cancel = false;
    SECTION("exception after writing") {}
    SECTION("cancellation before commit") { cancel = true; }
    auto plan = one_node_plan();
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("MockNode", [&](const auto& node, RunContext& ctx) {
        ctx.put_data(node.node_id, "output", "MockSchema", "mock.type", payload("uncommitted"));
        if (cancel)
            ctx.request_cancel();
        else
            throw std::runtime_error("failed after output staging");
    }));
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    RunContext context("output-rollback", "generic");
    context.put_data("node", "input", "MockSchema", "mock.type",
                     payload("retain diagnostic input"));
    const auto result = executor.execute(plan, context);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.succeeded == 0);
    REQUIRE((cancel ? result.cancelled : result.failed) == 1);
    REQUIRE_FALSE(context.has_data("node", "output", "MockSchema", "mock.type"));
    REQUIRE(context.has_data("node", "input", "MockSchema", "mock.type"));
}

TEST_CASE("Cache provider exceptions remain misses and do not fail valid computation",
          "[runtime][performance][defensive]") {
    class FaultyCache final : public cache::CacheStore {
    public:
        Status put(const cache::CacheKey&, const cache::CacheEntry&) override {
            throw std::runtime_error("write fault");
        }
        Result<cache::CacheEntry> get(const cache::CacheKey&) override {
            throw std::runtime_error("read fault");
        }
        Status remove(const cache::CacheKey&) override { return Status::Ok(); }
        bool exists(const cache::CacheKey&) const override { return false; }
        const cache::CachePolicy& policy() const override { return policy_; }

    private:
        cache::CachePolicy policy_;
    } store;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("MockNode", [](const auto& node, RunContext& ctx) {
        ctx.put_data(node.node_id, "output", "MockSchema", "mock.type", payload("valid"));
    }));
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    RunContext context("cache-fault", "generic");
    context.set_cache_store(&store);
    REQUIRE(executor.execute(one_node_plan(), context).all_succeeded);
    REQUIRE(context.get_data("node", "output", "MockSchema", "mock.type") == payload("valid"));
    REQUIRE_FALSE(context.diagnostic_sink().collect_all().empty());
}

TEST_CASE("Scheduler failure propagation visits a long dependency chain once",
          "[runtime][performance][scheduler]") {
    Scheduler scheduler;
    constexpr TaskId count = 4096;
    scheduler.register_task(1, {});
    for (TaskId id = 2; id <= count; ++id) scheduler.register_task(id, {id - 1});
    REQUIRE(scheduler.take_ready_tasks() == std::vector<TaskId>{1});
    scheduler.mark_completed(1, false);
    REQUIRE(scheduler.all_done());
    REQUIRE(scheduler.take_cancelled_tasks().size() == count - 1);
    scheduler.mark_cancelled(2);
    REQUIRE(scheduler.take_cancelled_tasks().empty());
}
