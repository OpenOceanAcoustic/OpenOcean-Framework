/// @file test_new_modules.cpp
/// @brief 新补全模块的单元测试：
///   MemoryPool / BlockingQueue / Future+Promise / Latch / ScopeGuard /
///   Scheduler / NodeContext / AtomicFileWriter

#include "openocean/memory/memory_pool.hpp"
#include "openocean/concurrency/blocking_queue.hpp"
#include "openocean/concurrency/future.hpp"
#include "openocean/concurrency/latch.hpp"
#include "openocean/resource/scope_guard.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/runtime/node_context.hpp"

#include <cstdio>
#include <cstring>
#include <atomic>
#include <thread>
#include <vector>

using namespace openocean;

static int g_fail = 0;
static int g_total = 0;

#define T(cond, msg) do { ++g_total; if(!(cond)){std::fprintf(stderr,"FAIL L%d: %s\n",__LINE__,msg);++g_fail;}else{std::printf("  PASS: %s\n",msg);}} while(0)

// =============================================================================
// MemoryPool
// =============================================================================
static void test_memory_pool() {
    std::printf("\n[MemoryPool 3层]\n");
    using namespace memory;

    MemoryPool pool(MemoryBudget{.max_bytes = 64*1024*1024});

    // Tier 1: small allocation
    auto b1 = pool.allocate(128, 16);
    T(b1.valid(), "T1 128B分配");
    T(b1.size_bytes() == 128, "T1 size正确");
    pool.release(std::move(b1));

    // Tier 1: reuse from bucket
    auto b2 = pool.allocate(128, 16);
    T(b2.valid(), "T1 复用分配");
    T(pool.bucket_hits()[2] > 0 || pool.bucket_misses()[2] > 0, "T1 bucket统计");

    // Tier 2: Arena
    auto b3 = pool.allocate(65536, 64);  // 64KB → Arena
    T(b3.valid(), "T2 Arena分配");
    T(b3.size_bytes() == 65536, "T2 size正确");

    // Tier 3: Oversized
    auto b4 = pool.allocate(512*1024, 64);  // 512KB → system
    T(b4.valid(), "T3 直通分配");

    // Budget enforcement
    MemoryPool tight(MemoryBudget{.max_bytes = 1024});
    auto b5 = tight.allocate(512, 8);
    T(b5.valid(), "预算内分配");
    auto b6 = tight.allocate(600, 8);
    T(!b6.valid(), "超出预算拒绝");
    T(tight.stats().failed_allocations > 0, "failed统计");

    // reset_arenas
    MemoryPool apool;
    auto ba = apool.allocate(4096, 16);
    T(ba.valid(), "reset前分配");
    apool.reset_arenas();
    T(apool.stats().bytes_allocated == 0, "reset清零统计");
}

// =============================================================================
// BlockingQueue
// =============================================================================
static void test_blocking_queue() {
    std::printf("\n[BlockingQueue]\n");
    using namespace concurrency;

    BlockingQueue<int> q(4);

    T(q.push(1), "push(1)");
    T(q.push(2), "push(2)");
    T(q.size() == 2, "size==2");

    auto v = q.try_pop();
    T(v.has_value() && *v == 1, "try_pop==1");

    T(q.try_push(3), "try_push(3)");

    q.close();
    T(q.is_closed(), "close()");
    T(!q.push(4), "关闭后push失败");

    // 已入队的仍可取出
    auto v2 = q.pop();
    T(v2.has_value(), "关闭后仍可取");
}

// =============================================================================
// Future + Promise
// =============================================================================
static void test_future_promise() {
    std::printf("\n[Future+Promise]\n");
    using namespace concurrency;

    Promise<int> p;
    auto f = p.get_future();
    T(f.valid(), "Future valid");
    T(!f.is_ready(), "初始未就绪");

    p.set_value(42);
    T(f.is_ready(), "set_value后就绪");
    T(f.get() == 42, "get()==42");

    // move-only type
    Promise<std::string> ps;
    auto fs = ps.get_future();
    ps.set_value(std::string("hello"));
    T(fs.get() == "hello", "move-only string");

    // thread
    Promise<int> pt;
    auto ft = pt.get_future();
    std::thread([pt = std::move(pt)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        pt.set_value(99);
    }).detach();
    T(ft.get() == 99, "跨线程传递");
}

// =============================================================================
// Latch
// =============================================================================
static void test_latch() {
    std::printf("\n[Latch]\n");
    using namespace concurrency;

    Latch latch(3);
    T(latch.count() == 3, "count==3");
    T(!latch.try_wait(), "未归零时try_wait=false");

    latch.count_down(2);
    T(latch.count() == 1, "count_down(2)");

    latch.count_down();
    T(latch.try_wait(), "归零后try_wait=true");

    // multithread
    Latch latch2(4);
    std::atomic<int> arrived{0};
    auto worker = [&]() {
        arrived.fetch_add(1);
        latch2.count_down();
    };
    std::thread t1(worker), t2(worker), t3(worker), t4(worker);
    latch2.wait();
    T(arrived.load() == 4, "全部到达");
    t1.join(); t2.join(); t3.join(); t4.join();
}

// =============================================================================
// ScopeGuard
// =============================================================================
static void test_scope_guard() {
    std::printf("\n[ScopeGuard]\n");
    using namespace resource;

    bool fired = false;
    {
        auto guard = make_scope_guard([&]() noexcept { fired = true; });
        T(guard.active(), "active");
    }
    T(fired, "析构触发");

    bool not_fired = false;
    {
        auto guard = make_scope_guard([&]() noexcept { not_fired = true; });
        guard.dismiss();
    }
    T(!not_fired, "dismiss取消");

    // move
    bool moved_fired = false;
    {
        auto g1 = make_scope_guard([&]() noexcept { moved_fired = true; });
        auto g2 = std::move(g1);
        T(!g1.active(), "move源dismiss");
        T(g2.active(), "move目标active");
    }
    T(moved_fired, "move后析构触发");
}

// =============================================================================
// Scheduler
// =============================================================================
static void test_scheduler() {
    std::printf("\n[Scheduler]\n");
    using namespace runtime;

    Scheduler sched;
    sched.register_task(1, {});
    sched.register_task(2, {1});
    sched.register_task(3, {1, 2});

    auto ready = sched.take_ready_tasks();
    T(ready.size() == 1 && ready[0] == 1, "初始Ready: task1");

    sched.mark_completed(1, true, nullptr);
    auto ready2 = sched.take_ready_tasks();
    T(ready2.size() == 1 && ready2[0] == 2, "task1完成→task2 Ready");

    sched.mark_completed(2, true, nullptr);
    auto ready3 = sched.take_ready_tasks();
    T(ready3.size() == 1 && ready3[0] == 3, "task2完成→task3 Ready");

    sched.mark_completed(3, true, nullptr);
    T(sched.all_done(), "全部完成");

    // 重置
    sched.clear();
    T(sched.pending_count() == 0, "clear后空");
}

// =============================================================================
// NodeContext
// =============================================================================
static void test_node_context() {
    std::printf("\n[NodeContext]\n");
    using namespace runtime;

    NodeContext ctx("node-A", "run-001");
    T(ctx.node_id() == "node-A", "node_id");
    T(ctx.run_id() == "run-001", "run_id");

    // 输入
    ctx.set_input(PortValue{"freq", std::any(1000.0), "double"});
    auto freq = ctx.get_input<double>("freq");
    T(freq != nullptr && *freq == 1000.0, "get_input<double>");

    auto missing = ctx.get_input<int>("nonexistent");
    T(missing == nullptr, "get_input缺端口");

    // 输出
    ctx.set_output("result", 42);
    auto outputs = ctx.take_outputs();
    T(outputs.size() == 1 && outputs[0].name == "result", "set_output + take_outputs");

    // 诊断
    ctx.emit_diagnostic(diagnostics::Diagnostic::error("E", "err"));
    auto diags = ctx.take_diagnostics();
    T(diags.size() == 1 && diags[0].node_id == "node-A", "diagnostic自动带node_id");
}

// =============================================================================
// AtomicFileWriter
// =============================================================================
static void test_atomic_file_writer() {
    std::printf("\n[AtomicFileWriter]\n");
    using namespace resource;

    std::string path =
#ifdef _WIN32
        "C:/Temp/oo_atomic_test.txt";
#else
        "/tmp/oo_atomic_test.txt";
#endif

    // 清理
    std::remove(path.c_str());

    {
        AtomicFileWriter writer(path);
        T(!writer.is_open(), "初始未打开");
        T(writer.open().ok(), "open");
        T(writer.is_open(), "is_open");

        const char* data = "hello atomic world";
        T(writer.write(data, std::strlen(data)).ok(), "write");
        T(writer.commit().ok(), "commit");
        T(writer.committed(), "committed");
    }

    // 验证文件内容
    std::FILE* f = std::fopen(path.c_str(), "r");
    T(f != nullptr, "文件存在");
    char buf[64] = {};
    std::fgets(buf, sizeof(buf), f);
    std::fclose(f);
    T(std::string(buf).find("hello atomic") != std::string::npos, "内容正确");

    std::remove(path.c_str());
}

// =============================================================================
// 入口
// =============================================================================
int main() {
    std::printf("══════════════════════════════════════\n");
    std::printf("  OpenOcean 新补全模块测试\n");
    std::printf("══════════════════════════════════════\n");

    test_memory_pool();
    test_blocking_queue();
    test_future_promise();
    test_latch();
    test_scope_guard();
    test_scheduler();
    test_node_context();
    test_atomic_file_writer();

    std::printf("\n══════════════════════════════════════\n");
    std::printf("  总计: %d 项, 通过: %d, 失败: %d\n",
                g_total, g_total - g_fail, g_fail);
    std::printf("══════════════════════════════════════\n");

    return g_fail > 0 ? 1 : 0;
}
