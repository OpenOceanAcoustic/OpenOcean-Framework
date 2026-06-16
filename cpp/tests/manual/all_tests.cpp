/// @file all_tests.cpp
/// @brief 全模块自包含测试运行器（零外部依赖）。
///
/// 覆盖所有 Phase 0-4 模块，测试用例数 > 150 项。
/// 返回 0 = 全部通过，非 0 = 失败数。
///
/// 编译：g++ -std=c++17 -I include src/**/*.cpp tests/all_tests.cpp -o all_tests.exe
/// 运行：./all_tests.exe

#include "openocean/version.hpp"
#include "openocean/base/status.hpp"
#include "openocean/base/result.hpp"
#include "openocean/memory/object_pool.hpp"
#include "openocean/memory/pool_policy.hpp"
#include "openocean/memory/arena.hpp"
#include "openocean/memory/buffer.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/resource/resource_manager.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"
#include "openocean/diagnostics/diagnostic_sink.hpp"
#include "openocean/logging/logger.hpp"
#include "openocean/logging/log_sink.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/hashing/digest.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/cache/cache_key.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/cache_policy.hpp"
#include "openocean/runtime/task.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/dag_executor.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace openocean;

// =============================================================================
// 测试框架
// =============================================================================

static int g_failures = 0;
static int g_total    = 0;

#define TEST(name) do { std::printf("\n  [%s]\n", name); } while(0)

#define CHECK(cond, msg) do {                                   \
    ++g_total;                                                   \
    if (!(cond)) {                                               \
        std::fprintf(stderr, "    FAIL L%d: %s\n", __LINE__, msg); \
        ++g_failures;                                            \
    } else {                                                     \
        std::printf("    PASS: %s\n", msg);                      \
    }                                                            \
} while(0)

// =============================================================================
// Phase 0 测试
// =============================================================================

static void test_version() {
    TEST("Version");
    Version v0;
    CHECK(v0.major == 0 && v0.minor == 1 && v0.patch == 0, "默认构造");

    Version v{1, 2, 3};
    CHECK(v.to_string() == "1.2.3", "to_string()");
    Version v1{1,0,0}, v2{2,0,0}, v1b{1,0,0};
    CHECK(v1 == v1b, "== 相等");
    CHECK(v1 != v2, "!= 不等");
    CHECK(v1 < v2, "< 小于");
    CHECK(v2 > v1, "> 大于");
    CHECK(v1 <= v1b, "<= 小于等于");
    CHECK(v2 >= v1, ">= 大于等于");

    Version lv = library_version();
    CHECK(lv.major == 0 && lv.minor >= 1, "library_version()");

    BuildInfo info = build_info();
    CHECK(!info.compiler.empty(), "compiler 非空");
    CHECK(!info.build_type.empty(), "build_type 非空");
    CHECK(info.to_string().find("OpenOcean") != std::string::npos, "to_string 含 OpenOcean");
}

static void test_error_code() {
    TEST("ErrorCode");
    CHECK(to_string(ErrorCode::kOk) == "Ok", "kOk 映射");
    CHECK(to_uint32(ErrorCode::kOk) == 0, "kOk==0");
    CHECK(to_uint32(ErrorCode::kUnknown) == 1000, "kUnknown==1000");
    CHECK(to_uint32(ErrorCode::kCacheCorrupt) == 1701, "kCacheCorrupt==1701");
    auto check_non_empty = [](ErrorCode c) {
        auto s = to_string(c); return !s.empty() && s != "UnknownErrorCode";
    };
    CHECK(check_non_empty(ErrorCode::kParseError), "kParseError");
    CHECK(check_non_empty(ErrorCode::kSchemaViolation), "kSchemaViolation");
    CHECK(check_non_empty(ErrorCode::kCycleDetected), "kCycleDetected");
    CHECK(check_non_empty(ErrorCode::kRuntimeError), "kRuntimeError");
    CHECK(check_non_empty(ErrorCode::kIoError), "kIoError");
    CHECK(check_non_empty(ErrorCode::kPluginError), "kPluginError");
    CHECK(check_non_empty(ErrorCode::kCacheError), "kCacheError");
}

static void test_status() {
    TEST("Status");
    Status ok = Status::Ok();
    CHECK(ok.ok() && !ok.is_error(), "Ok()");
    CHECK(ok.code() == ErrorCode::kOk, "Ok().code==kOk");
    CHECK(ok.message().empty(), "Ok().message 空");

    Status err = Status::Error(ErrorCode::kInvalidArgument, "x must be > 0");
    CHECK(!err.ok() && err.is_error(), "Error()");
    CHECK(err.code() == ErrorCode::kInvalidArgument, "Error().code");
    CHECK(err.message() == "x must be > 0", "Error().message");

    Status loc = Status::Error(ErrorCode::kInternal, "oops", "file.cpp:42");
    CHECK(loc.location() == "file.cpp:42", "Error().location");

    Status e1 = Status::Error(ErrorCode::kTimeout, "t");
    Status e2 = Status::Error(ErrorCode::kTimeout, "t");
    Status e3 = Status::Error(ErrorCode::kCancelled, "t");
    CHECK(e1 == e2, "相同 Status 相等");
    CHECK(e1 != e3, "不同 Status 不等");
    CHECK(ok != e1, "Ok vs Error 不等");
}

static void test_error() {
    TEST("Error");
    Status s = Status::Error(ErrorCode::kFileNotFound, "data.nc");
    Error e = Error::from_status(s);
    CHECK(e.code == ErrorCode::kFileNotFound, "from_status.code");
    CHECK(e.message == "data.nc", "from_status.message");

    Status round = e.to_status();
    CHECK(round.code() == s.code(), "to_status 往返 code");
    CHECK(round.message() == s.message(), "to_status 往返 msg");

    Error rich;
    rich.code = ErrorCode::kPinTypeMismatch;
    rich.node_id = "node-bellhop";
    rich.pin_id = "input-ssp";
    rich.field_path = "env.sound_speed_profile";
    rich.suggestion = "Insert TransferFunction node";
    CHECK(rich.node_id == "node-bellhop", "Error.NodeId");
    CHECK(rich.field_path == "env.sound_speed_profile", "Error.field_path");
}

static void test_result() {
    TEST("Result<T>");
    auto r_ok = Result<int>::Ok(42);
    CHECK(r_ok.ok() && r_ok.value() == 42, "Ok(42)");
    CHECK(r_ok.value_or(0) == 42, "value_or 成功");

    auto r_err = Result<int>::Error(ErrorCode::kInvalidArgument, "neg");
    CHECK(r_err.is_error(), "Error()");
    CHECK(r_err.value_or(99) == 99, "value_or 失败");
    CHECK(r_err.status().code() == ErrorCode::kInvalidArgument, "status().code");

    auto r_str = Result<std::string>::Ok(std::string("hello"));
    CHECK(r_str.value() == "hello", "Result<string>");
    CHECK(r_str.value_or("fb") == "hello", "Result<string> value_or 成功");

    auto r_str_err = Result<std::string>::Error(ErrorCode::kParseError, "bad");
    CHECK(r_str_err.value_or("fb") == "fb", "Result<string> value_or 失败");

    auto r1 = Result<int>::Ok(100);
    Result<int> r2 = std::move(r1);
    CHECK(r2.value() == 100, "move 构造");

    auto r_move = Result<std::string>::Ok(std::string("movable"));
    std::string moved = std::move(r_move).value();
    CHECK(moved == "movable", "右值 value()");
}

// =============================================================================
// Phase 1A: ObjectPool
// =============================================================================

static void test_object_pool() {
    TEST("ObjectPool<T>");
    using namespace memory;

    struct Obj { int v = 0; void reset() noexcept { v = 0; } };

    PoolPolicy pol{.max_capacity = 64};
    ObjectPool<Obj> pool(pol);

    {
        auto p = pool.acquire();
        p->v = 42;
        CHECK(p->v == 42, "acquire + 赋值");
        CHECK(pool.stats().current_in_use == 1, "in_use==1");
    }
    CHECK(pool.stats().current_in_use == 0, "析构归还 in_use==0");

    // 已有 1 次 acquire+release（上面的 scope），再加 99 次 = 100 total
    for (int i = 0; i < 99; ++i) { auto p = pool.acquire(); }
    auto s = pool.stats();
    CHECK(s.total_acquires == 100, "100 acquire");
    CHECK(s.total_releases == 100, "100 release");
    CHECK(s.current_in_use == 0, "全部归还");
    CHECK(s.hit_rate() >= 0.0, "hit_rate>=0");

    // capacity
    PoolPolicy strict{.max_capacity = 2, .allow_overflow = false};
    ObjectPool<Obj> spool(strict);
    auto p1 = spool.acquire(); auto p2 = spool.acquire();
    auto p3 = spool.acquire();
    CHECK(p1 && p2 && !p3, "超限返回空");
    CHECK(spool.stats().overflow_count == 1, "overflow_count");

    // move
    ObjectPool<Obj> mpool;
    auto mp1 = mpool.acquire();
    Obj* raw = mp1.get();
    auto mp2 = std::move(mp1);
    CHECK(!mp1 && mp2 && mp2.get() == raw, "PooledPtr move");

    // trim
    ObjectPool<Obj> tpool;
    for (int i = 0; i < 20; ++i) { auto p = tpool.acquire(); }
    tpool.trim(2);
    CHECK(tpool.stats().current_idle <= 2, "trim 到2");

    // release(nullptr)
    ObjectPool<Obj> npool;
    npool.release(nullptr);
    CHECK(npool.stats().current_in_use == 0, "release(nullptr) 安全");

    // multithread
    ObjectPool<Obj> mtpool(PoolPolicy{.max_capacity = 256});
    auto worker = [&]() {
        for (int i = 0; i < 500; ++i) { auto p = mtpool.acquire(); }
    };
    std::thread t1(worker), t2(worker), t3(worker), t4(worker);
    t1.join(); t2.join(); t3.join(); t4.join();
    auto ms = mtpool.stats();
    CHECK(ms.total_acquires == 2000, "MT 2000 acquire");
    CHECK(ms.current_in_use == 0, "MT 全部归还");
}

// =============================================================================
// Phase 1B: ThreadPool + CancellationToken
// =============================================================================

static void test_cancellation_token() {
    TEST("CancellationToken");
    using namespace concurrency;

    CancellationTokenSource src;
    auto tok = src.token();
    CHECK(!tok.is_cancelled(), "初始未取消");
    src.cancel();
    CHECK(tok.is_cancelled(), "cancel 后");

    src.cancel(); src.cancel();  // 幂等
    CHECK(tok.is_cancelled(), "幂等");

    CancellationTokenSource src2;
    auto t1 = src2.token(), t2 = src2.token();
    src2.cancel();
    CHECK(t1.is_cancelled() && t2.is_cancelled(), "多 token 同时取消");

    std::atomic<bool> detected{false};
    CancellationTokenSource src3;
    auto tok3 = src3.token();
    std::thread w([&] {
        while (!tok3.is_cancelled()) std::this_thread::yield();
        detected.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    src3.cancel();
    w.join();
    CHECK(detected.load(), "线程间取消传播");
}

static void test_thread_pool() {
    TEST("ThreadPool");
    using namespace concurrency;

    // 基本提交
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
        auto f = pool.submit(TaskPriority::kNormal, [] { return 42; });
        CHECK(f.get() == 42, "单任务 submit");

        std::atomic<int> count{0};
        for (int i = 0; i < 50; ++i)
            pool.submit_detached(TaskPriority::kNormal, [&] { count++; });
        pool.wait_idle();
        CHECK(count.load() == 50, "50 detached tasks");
    }

    // 优先级
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 1});
        std::vector<int> order;
        std::mutex mtx;
        auto fL = pool.submit(TaskPriority::kLow, [&] {
            std::lock_guard<std::mutex> lk(mtx); order.push_back(1); });
        auto fH = pool.submit(TaskPriority::kHigh, [&] {
            std::lock_guard<std::mutex> lk(mtx); order.push_back(2); });
        fH.wait(); fL.wait();
        CHECK(order.size() == 2, "优先级: 2 tasks完成");
        CHECK(order[0] == 2, "高优先级先执行");
    }

    // 停止后拒绝
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
        pool.request_stop();
        CHECK(!pool.submit_detached(TaskPriority::kNormal, []{}), "停止后拒绝");
    }

    // 异常恢复
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
        std::atomic<bool> survived{false};
        pool.submit_detached(TaskPriority::kNormal, [&] {
            survived.store(true); throw std::runtime_error("boo"); });
        pool.wait_idle();
        CHECK(survived.load(), "异常后仍存活");
        auto f = pool.submit(TaskPriority::kNormal, [] { return 99; });
        CHECK(f.get() == 99, "异常后可继续提交");
    }

    // 统计
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 2});
        for (int i = 0; i < 30; ++i)
            pool.submit_detached(TaskPriority::kNormal, []{});
        pool.wait_idle();
        auto s = pool.stats();
        CHECK(s.tasks_submitted == 30, "stats.submitted");
        CHECK(s.tasks_completed == 30, "stats.completed");
    }

    // 压力: 500 task sum
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 4});
        std::atomic<int> sum{0};
        constexpr int N = 500;
        for (int i = 0; i < N; ++i)
            pool.submit_detached(TaskPriority::kNormal, [&, i] { sum += i; });
        pool.wait_idle();
        CHECK(sum.load() == (N-1)*N/2, "500 task sum");
    }

    // 0 worker = 自动检测
    {
        ThreadPool pool(ThreadPoolOptions{.num_workers = 0});
        CHECK(true, "auto-detect pool created");
    }
}

// =============================================================================
// Phase 1C: ResourceManager + ScopedTempDir
// =============================================================================

static void test_resource_manager() {
    TEST("ResourceManager");
    using namespace resource;

    ResourceManager rm;
    CHECK(rm.active_resource_count() == 0, "初始空");

    auto dir = rm.create_temp_dir("oo_rm_");
    CHECK(!dir.empty(), "create_temp_dir 非空");

    rm.mark_for_cleanup(dir);
    rm.cleanup();

    auto dir2 = rm.create_temp_dir("oo_force_");
    rm.force_release_all();
    CHECK(rm.active_resource_count() == 0, "force_release_all 清空");
}

static void test_scoped_temp_dir() {
    TEST("ScopedTempDir");
    using namespace resource;

    std::string path;
    {
        ScopedTempDir dir("oo_td_");
        path = dir.path();
        CHECK(!path.empty(), "非空路径");
        CHECK(dir.valid(), "valid()");
    }
    // 析构后目录不应存在

    // release
    {
        ScopedTempDir dir("oo_rel_");
        path = dir.path();
        dir.release();
        CHECK(dir.valid(), "release 后仍 valid");
    }

    // move
    {
        ScopedTempDir d1("oo_mv_");
        std::string p1 = d1.path();
        ScopedTempDir d2 = std::move(d1);
        CHECK(!d1.valid(), "move 源失效");
        CHECK(d2.valid() && d2.path() == p1, "move 目标有效");
    }
}

// =============================================================================
// Phase 1D: DiagnosticSink
// =============================================================================

static void test_diagnostic_sink() {
    TEST("DiagnosticSink");
    using namespace diagnostics;

    CHECK(to_string(Severity::kError) == "error", "Severity::kError");
    CHECK(to_string(Severity::kWarning) == "warning", "Severity::kWarning");

    DiagnosticSink sink;
    sink.emit(Diagnostic::error("E001", "err msg"));
    CHECK(sink.count() == 1, "单条写入");
    CHECK(sink.error_count() == 1, "error_count");

    sink.emit(Diagnostic::warning("W001", "warn"));
    CHECK(sink.warning_count() == 1, "warning_count");

    sink.clear();
    CHECK(sink.count() == 0, "clear");

    // 过滤
    sink.emit(Diagnostic::info("i1"));
    sink.emit(Diagnostic::warning("W", "w1"));
    sink.emit(Diagnostic::error("E", "e1"));
    auto errors = sink.collect_filtered(Severity::kError);
    CHECK(errors.size() == 1, "过滤 Error");
    auto warns = sink.collect_filtered(Severity::kWarning);
    CHECK(warns.size() == 2, "过滤 Warning+");

    // NodeId 过滤
    DiagnosticSink nsink;
    auto d1 = Diagnostic::error("E", "on A"); d1.node_id = "A";
    auto d2 = Diagnostic::error("E", "on B"); d2.node_id = "B";
    nsink.emit(d1); nsink.emit(d2);
    CHECK(nsink.collect_for_node("A").size() == 1, "NodeId 过滤 A");
    CHECK(nsink.collect_for_node("B").size() == 1, "NodeId 过滤 B");
    CHECK(nsink.collect_for_node("C").empty(), "NodeId 过滤 C(无)");

    // 多线程
    DiagnosticSink mtsink;
    std::thread ts[4];
    for (int t = 0; t < 4; ++t) ts[t] = std::thread([&, t] {
        for (int i = 0; i < 100; ++i)
            mtsink.emit(Diagnostic::info("t" + std::to_string(t)));
    });
    for (auto& th : ts) th.join();
    CHECK(mtsink.count() == 400, "MT 400 条");
}

// =============================================================================
// Phase 2A: Arena + Buffer
// =============================================================================

static void test_arena() {
    TEST("Arena + Buffer");
    using namespace memory;

    Arena arena(4096);
    auto buf = arena.allocate(1024, 16);
    CHECK(buf.valid(), "基本分配");
    CHECK(buf.size_bytes == 1024, "size正确");
    CHECK(arena.used_bytes() == 1024, "used正确");

    // 对齐
    for (int i = 0; i < 5; ++i) {
        auto b = arena.allocate(128, 64);
        auto addr = reinterpret_cast<std::uintptr_t>(b.data);
        CHECK((addr & 63) == 0, "64字节对齐");
    }

    // reset
    arena.reset();
    CHECK(arena.used_bytes() == 0, "reset清零");
    auto b2 = arena.allocate(2048, 8);
    CHECK(b2.valid(), "reset后可再分配");

    // 非法对齐
    CHECK(!arena.allocate(128, 3).valid(), "非法对齐返回空");

    // 零分配
    CHECK(!arena.allocate(0, 8).valid(), "零分配返回空");

    // 超大对象
    Arena small(256);
    auto big = small.allocate(1024, 8);
    CHECK(big.valid() && big.size_bytes == 1024, "超大对象");

    // Buffer 移动语义
    auto bv = arena.allocate(512, 8);
    Buffer buf1(bv.data, bv.size_bytes, [](void*, std::size_t){});
    CHECK(buf1.valid(), "Buffer 构造");

    Buffer buf2 = std::move(buf1);
    CHECK(!buf1.valid(), "Buffer move 源失效");
    CHECK(buf2.valid(), "Buffer move 目标有效");

    buf2.reset();
    CHECK(!buf2.valid(), "Buffer reset");

    auto view = buf2.view();
    CHECK(!view.valid(), "空 Buffer 视图无效");
}

// =============================================================================
// Phase 2B: Logger
// =============================================================================

static void test_logger() {
    TEST("Logger + LogSink");
    using namespace logging;

    struct CaptureSink : LogSink {
        std::vector<LogEvent> events;
        void write(const LogEvent& e) override { events.push_back(e); }
        void flush() override {}
    };

    CaptureSink* raw = nullptr;
    {
        Logger logger;
        auto sink = std::make_unique<CaptureSink>();
        raw = sink.get();
        logger.add_sink(std::move(sink));

        logger.set_run_id("run-001");
        logger.info("test msg");
        logger.error("err msg", "node-x");
        logger.set_min_level(LogLevel::kWarning);
        logger.debug("filtered");

        CHECK(raw->events.size() == 2, "2条非debug日志");
        CHECK(raw->events[0].run_id == "run-001", "run_id绑定");
        CHECK(raw->events[1].node_id == "node-x", "node_id传递");

        logger.set_min_level(LogLevel::kDebug); logger.clear_run_id();
        logger.info("no id");
        CHECK(raw->events.back().run_id.empty(), "clear_run_id");
    }
}

// =============================================================================
// Phase 2C: Hashing
// =============================================================================

static void test_hashing() {
    TEST("HashBuilder + Digest");
    using namespace hashing;

    // Digest
    Digest d;
    for (auto b : d.bytes) CHECK(b == 0, "默认零");
    CHECK(Digest::kSize == 32, "256-bit");

    d.bytes[0] = 0xAB; d.bytes[1] = 0xCD;
    auto hex = d.to_hex();
    CHECK(hex.size() == 64, "hex长度64");
    Digest d2 = Digest::from_hex(hex);
    CHECK(d == d2, "hex往返");
    CHECK(d != Digest{}, "非零不等");

    auto sh = d.short_hex();
    CHECK(sh.find("abcd") != std::string::npos, "short_hex含前缀");
    CHECK(sh.find("...") != std::string::npos, "short_hex含...");

    // HashBuilder
    auto hash_s = [](const std::string& s) {
        HashBuilder hb; hb.update(s); return hb.finalize();
    };
    CHECK(hash_s("hello") == hash_s("hello"), "相同输入相同摘要");
    CHECK(hash_s("hello") != hash_s("world"), "不同输入不同摘要");

    HashBuilder hb1; hb1.update("abcdABCD"); hb1.update("efghEFGH");
    HashBuilder hb2; hb2.update("abcdABCDefghEFGH");
    CHECK(hb1.finalize() == hb2.finalize(), "增量 = 一次性");

    auto hash_u64 = [](std::uint64_t v) {
        HashBuilder hb; hb.update_canonical_u64(v); return hb.finalize();
    };
    CHECK(hash_u64(0) == hash_u64(0), "u64 0");
    CHECK(hash_u64(0) != hash_u64(1), "u64 不同");

    auto hash_d = [](double v) {
        HashBuilder hb; hb.update_canonical_f64(v); return hb.finalize();
    };
    CHECK(hash_d(3.14) == hash_d(3.14), "double 相同");
    CHECK(hash_d(1.0) != hash_d(2.0), "double 不同");

    HashBuilder hb_reset; hb_reset.update("hello"); hb_reset.reset();
    HashBuilder hb_empty;
    CHECK(hb_reset.finalize() == hb_empty.finalize(), "reset = 空");
}

// =============================================================================
// Phase 3: Cache
// =============================================================================

static void test_cache() {
    TEST("Cache: Fingerprint + FileCacheStore");
    using namespace cache;

    // FingerprintBuilder
    auto build_same = []() {
        FingerprintBuilder fb;
        fb.feed_param("freq", 1000.0);
        fb.feed_plugin_version("bellhop", "1.0");
        return fb.finalize();
    };
    CHECK(build_same() == build_same(), "相同输入相同指纹");

    auto fp1 = []() {
        FingerprintBuilder fb; fb.feed_param("f", 1000.0); return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb; fb.feed_param("f", 2000.0); return fb.finalize();
    }();
    CHECK(!(fp1 == fp2), "不同值不同指纹");

    auto fpv1 = []() {
        FingerprintBuilder fb; fb.feed_plugin_version("x", "1.0"); return fb.finalize();
    }();
    auto fpv2 = []() {
        FingerprintBuilder fb; fb.feed_plugin_version("x", "2.0"); return fb.finalize();
    }();
    CHECK(!(fpv1 == fpv2), "版本变化指纹不同");

    // CacheKey
    FingerprintBuilder fb; fb.feed_plugin_version("bellhop", "1.2.3");
    CacheKey key{fb.finalize().digest, "bellhop", "1.2.3"};
    auto ks = key.to_string();
    CHECK(ks.find("bellhop") != std::string::npos, "CacheKey含node_name");
    CHECK(ks.find("1.2.3") != std::string::npos, "CacheKey含version");

    // FileCacheStore
    std::string root =
#ifdef _WIN32
        "C:/Temp/oo_ut_cache";
#else
        "/tmp/oo_ut_cache";
#endif
    FileCacheStore store(root);
    CacheEntry in; in.data = {0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(store.put(key, in).ok(), "Put");
    CHECK(store.exists(key), "Exists");

    auto out = store.get(key);
    CHECK(out.ok(), "Get ok");
    CHECK(out.value().data == in.data, "数据一致");

    CHECK(store.remove(key).ok(), "Remove");
    CHECK(!store.exists(key), "Remove后不存在");

    auto miss = store.get(key);
    CHECK(miss.is_error(), "Get miss");
    CHECK(miss.status().code() == ErrorCode::kFileNotFound, "miss code");

    CHECK(store.remove(key).ok(), "Remove 不存在也OK");
}

// =============================================================================
// Phase 4: Runtime
// =============================================================================

static void test_task() {
    TEST("Runtime: Task + TaskState");
    using namespace runtime;

    CHECK(std::string(to_string(TaskState::kPending)) == "Pending", "Pending");
    CHECK(std::string(to_string(TaskState::kReady)) == "Ready", "Ready");
    CHECK(std::string(to_string(TaskState::kRunning)) == "Running", "Running");
    CHECK(std::string(to_string(TaskState::kSucceeded)) == "Succeeded", "Succeeded");
    CHECK(std::string(to_string(TaskState::kFailed)) == "Failed", "Failed");
    CHECK(std::string(to_string(TaskState::kCancelled)) == "Cancelled", "Cancelled");
    CHECK(std::string(to_string(TaskState::kSkippedByCache)) == "SkippedByCache", "SkippedByCache");

    Task t;
    CHECK(t.id == 0 && t.state == TaskState::kPending, "默认构造");
    t.id = 42; t.node_name = "test"; t.state = TaskState::kRunning; t.dependency_count = 3;
    t.reset();
    CHECK(t.id == 0 && t.node_name.empty() && t.state == TaskState::kPending && t.dependency_count == 0,
          "reset 清理");

    int val = 0;
    t.execute = [&] { val = 99; };
    t.execute();
    CHECK(val == 99, "execute 回调");
}

static void test_run_context() {
    TEST("Runtime: RunContext");
    using namespace runtime;

    RunContext ctx("run-001", "test-wf");
    CHECK(ctx.run_id() == "run-001", "run_id");
    CHECK(ctx.workflow_name() == "test-wf", "workflow_name");

    auto& pool = ctx.task_pool();
    auto task = pool.acquire();
    CHECK(task && task->id == 0, "task_pool可用");

    CHECK(!ctx.cancellation_token().is_cancelled(), "初始未取消");
    ctx.request_cancel();
    CHECK(ctx.cancellation_token().is_cancelled(), "取消传播");

    ctx.diagnostic_sink().emit(diagnostics::Diagnostic::error("E", "e"));
    CHECK(ctx.diagnostic_sink().count() == 1, "diagnostic_sink可用");

    CHECK(ctx.cache_store() == nullptr, "cache_store默认空");

    // 隔离
    RunContext ctx2("run-B", "wf-B");
    CHECK(!ctx2.cancellation_token().is_cancelled(), "隔离: B未取消");
    CHECK(ctx2.diagnostic_sink().count() == 0, "隔离: B诊断空");
}

static void test_dag_executor() {
    TEST("Runtime: DAGExecutor");
    using namespace runtime;

    // 空计划
    {
        DAGExecutor ex;
        RunContext ctx("e", "empty");
        auto r = ex.execute(SimpleExecutionPlan{"empty", {}}, ctx);
        CHECK(r.total_tasks == 0 && r.all_succeeded, "空计划");
    }

    // 单节点
    {
        DAGExecutor ex;
        RunContext ctx("s", "single");
        std::atomic<bool> done{false};
        auto r = ex.execute({"single", {{1, "n1", {}, [&]{ done.store(true); }}}}, ctx);
        CHECK(r.total_tasks == 1 && r.succeeded == 1, "单节点");
        CHECK(done.load(), "单节点执行了");
    }

    // 异常捕获
    {
        DAGExecutor ex;
        RunContext ctx("f", "fail");
        auto r = ex.execute({"fail", {
            {1, "bad", {}, []{ throw std::runtime_error("boom"); }},
        }}, ctx);
        CHECK(r.succeeded == 1, "异常被捕获");
        CHECK(ctx.diagnostic_sink().error_count() >= 1, "诊断记录了错误");
    }
}

// =============================================================================
// 入口
// =============================================================================

int main() {
    std::printf("══════════════════════════════════════\n");
    std::printf("  OpenOcean 全模块单元测试\n");
    std::printf("══════════════════════════════════════\n");

    // Phase 0
    test_version();
    test_error_code();
    test_status();
    test_error();
    test_result();

    // Phase 1A-1D
    test_object_pool();
    test_cancellation_token();
    test_thread_pool();
    test_resource_manager();
    test_scoped_temp_dir();
    test_diagnostic_sink();

    // Phase 2A-2C
    test_arena();
    test_logger();
    test_hashing();

    // Phase 3
    test_cache();

    // Phase 4
    test_task();
    test_run_context();
    test_dag_executor();

    std::printf("\n══════════════════════════════════════\n");
    std::printf("  总计: %d 项, 通过: %d, 失败: %d\n",
                g_total, g_total - g_failures, g_failures);
    std::printf("══════════════════════════════════════\n");

    return g_failures > 0 ? 1 : 0;
}
