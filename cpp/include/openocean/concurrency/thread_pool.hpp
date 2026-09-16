#pragma once
/// @file thread_pool.hpp
/// @brief ThreadPool — 工业级线程池：本地队列 + work stealing + IO 分离 + 优雅关闭。
///
/// 架构：
/// @code
///   submit() ──> [Global Queue] ──> (overflow / initial placement)
///                        │
///         ┌──────────────┼──────────────┐
///         ▼              ▼              ▼
///   ┌──────────┐  ┌──────────┐  ┌──────────┐
///   │ Worker 0 │  │ Worker 1 │  │ Worker N │  每 worker 有本地 MPMC 队列
///   │ local Q  │  │ local Q  │  │ local Q  │
///   └──────────┘  └──────────┘  └──────────┘
///         │              │              │
///         └──── work stealing (random victim) ──┘
///
///   ┌──────────┐  ┌──────────┐
///   │ IO Wkr 0 │  │ IO Wkr 1 │  独立 IO 线程池，不参与 work stealing
///   └──────────┘  └──────────┘
/// @endcode
///
/// 安全保证：
///   - 任务异常绝不传播到 worker 线程外（捕获 → 记录 → 继续）
///   - 析构保证所有 worker 线程安全退出（先 drain 队列，超时后强制退出）
///   - 所有公共方法均为线程安全
///   - CancellationToken 在任务执行前检查
///
/// 性能特性：
///   - 本地队列减少全局锁竞争（每个 worker 独立队列）
///   - Work stealing 保持负载均衡（idle worker 从 busy worker 偷任务）
///   - 原子操作 + memory_order 精确控制（无锁路径热优化）

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "cancellation_token.hpp"
#include "thread_pool_options.hpp"

namespace openocean {
namespace concurrency {

// =============================================================================
// ThreadPoolStats — 增强统计
// =============================================================================

struct ThreadPoolStats {
    // 任务计数
    std::size_t tasks_submitted = 0;
    std::size_t tasks_completed = 0;
    std::size_t tasks_failed = 0;
    std::size_t tasks_rejected = 0;
    std::size_t tasks_timed_out = 0;

    // 队列
    std::size_t global_queue_size = 0;
    std::size_t total_local_queue_size = 0;  ///< 所有 worker 本地队列总和

    // 线程
    std::size_t cpu_workers = 0;
    std::size_t io_workers = 0;
    std::size_t active_cpu_workers = 0;  ///< 当前正在执行任务的 CPU worker
    std::size_t active_io_workers = 0;

    // Work stealing
    std::size_t steal_attempts = 0;
    std::size_t steal_successes = 0;
};

// =============================================================================
// ThreadPool
// =============================================================================

class ThreadPool {
public:
    using TaskFunction = std::function<void()>;

    // -------------------------------------------------------------------------
    // 构造 / 析构
    // -------------------------------------------------------------------------

    explicit ThreadPool(ThreadPoolOptions options = ThreadPoolOptions{});
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;

    // -------------------------------------------------------------------------
    // 任务提交 — 有返回值
    // -------------------------------------------------------------------------

    /// @brief 提交 CPU 任务，返回 Future<T>。
    template <typename F, typename... Args>
    [[nodiscard]] auto submit(TaskPriority priority, F&& fn,
                              Args&&... args) -> std::future<decltype(fn(args...))> {
        return submit_impl(TaskKind::kCpuBound, priority, std::forward<F>(fn),
                           std::forward<Args>(args)...);
    }

    /// @brief 提交 IO 任务（路由到 IO worker），返回 Future<T>。
    template <typename F, typename... Args>
    [[nodiscard]] auto submit_io(TaskPriority priority, F&& fn,
                                 Args&&... args) -> std::future<decltype(fn(args...))> {
        return submit_impl(TaskKind::kIoBound, priority, std::forward<F>(fn),
                           std::forward<Args>(args)...);
    }

    // -------------------------------------------------------------------------
    // 任务提交 — 无返回值（fire-and-forget）
    // -------------------------------------------------------------------------

    /// @brief 提交 CPU 任务，无返回值。
    [[nodiscard]] bool submit_detached(TaskPriority priority, TaskFunction fn);

    /// @brief 提交 IO 任务，无返回值。
    [[nodiscard]] bool submit_io_detached(TaskPriority priority, TaskFunction fn);

    // -------------------------------------------------------------------------
    // CancellationToken 感知提交
    // -------------------------------------------------------------------------

    /// @brief 提交可取消的 CPU 任务。
    /// 任务执行前检查 token；若已取消，任务直接跳过。
    [[nodiscard]] bool submit_cancellable(TaskPriority priority, TaskFunction fn,
                                          CancellationToken token);

    // -------------------------------------------------------------------------
    // 生命周期
    // -------------------------------------------------------------------------

    /// @brief 请求停止（不接受新任务，已入队任务继续执行）。
    void request_stop();

    /// @brief 阻塞直到所有任务执行完毕（或超时）。
    /// @return true = 所有任务完成，false = 超时。
    [[nodiscard]] bool wait_idle(std::chrono::milliseconds timeout = std::chrono::milliseconds{0});

    /// @brief 优雅关闭：drain 队列 + 等待完成 + 停止线程。
    /// @param drain_timeout 等待已入队任务完成的最大时间。
    void shutdown(std::chrono::milliseconds drain_timeout = std::chrono::milliseconds{0});

    // -------------------------------------------------------------------------
    // 查询
    // -------------------------------------------------------------------------

    [[nodiscard]] ThreadPoolStats stats() const noexcept;
    [[nodiscard]] std::size_t active_workers() const noexcept {
        return cpu_workers_.size() + io_workers_.size();
    }
    [[nodiscard]] bool is_stopped() const noexcept { return stopped_.load(); }
    [[nodiscard]] const ThreadPoolOptions& options() const noexcept { return options_; }

private:
    // =========================================================================
    // 内部结构
    // =========================================================================

    /// @brief 全局队列任务条目。
    struct TaskEntry {
        TaskKind kind;
        TaskPriority priority;
        TaskFunction function;
        std::chrono::steady_clock::time_point enqueue_time;

        bool operator<(const TaskEntry& rhs) const noexcept {
            return static_cast<int>(priority) < static_cast<int>(rhs.priority);
        }
    };

    /// @brief 单个 worker 的本地队列（非线程安全，仅 owner worker 写入，其他 worker 窃取时加锁）。
    struct LocalQueue {
        std::deque<TaskEntry> tasks;
        std::mutex mutex;  // 仅在 work stealing 时使用
        std::atomic<std::size_t> size{0};
        std::atomic<std::uint64_t> steals_from{0};
        std::atomic<std::uint64_t> steals_to{0};
    };

    /// @brief Worker 类型。
    enum class WorkerKind { kCpu, kIo };

    // =========================================================================
    // 内部方法
    // =========================================================================

    /// @brief 通用提交模板（由 submit / submit_io 调用）。
    template <typename F, typename... Args>
    auto submit_impl(TaskKind kind, TaskPriority priority, F&& fn,
                     Args&&... args) -> std::future<decltype(fn(args...))>;

    /// @brief 入队到合适的队列（本地优先 → 全局 → 拒绝策略）。
    [[nodiscard]] bool enqueue(TaskKind kind, TaskPriority priority, TaskFunction fn);

    /// @brief CPU worker 主循环。
    void cpu_worker_loop(std::size_t worker_id);

    /// @brief IO worker 主循环。
    void io_worker_loop(std::size_t worker_id);

    /// @brief Work stealing：从随机 victim 的本地队列窃取任务。
    /// @return 窃取到的任务（可能为空）。
    [[nodiscard]] std::optional<TaskEntry> steal_task(std::size_t thief_id);

    /// @brief 从全局队列中取出指定类型的任务。调用方必须持有 global_mutex_。
    [[nodiscard]] std::optional<TaskEntry> pop_global_task_locked(TaskKind kind);

    /// @brief 设置线程名称（跨平台）。
    static void set_thread_name(const std::string& name);

    /// @brief 执行单个任务并捕获异常。
    void execute_task(const TaskEntry& entry);

    /// @brief 获取当前时间（用于超时检测）。
    [[nodiscard]] static std::chrono::steady_clock::time_point now() noexcept {
        return std::chrono::steady_clock::now();
    }

    // =========================================================================
    // 成员变量
    // =========================================================================

    [[nodiscard]] bool has_stealable_cpu_work(std::size_t thief_id) const noexcept;
    [[nodiscard]] std::size_t discard_queued_tasks();
    void rollback_pending_submission() noexcept;
    void notify_idle_if_idle() noexcept;

    ThreadPoolOptions options_;

    // CPU workers
    std::vector<std::thread> cpu_workers_;
    std::deque<LocalQueue> local_queues_;  // deque 不要求元素可移动

    // IO workers（独立线程，不参与 work stealing）
    std::vector<std::thread> io_workers_;

    // 全局队列（溢出 / 初始放置）
    std::priority_queue<TaskEntry> global_queue_;
    std::priority_queue<TaskEntry> global_io_queue_;
    std::size_t global_cpu_count_ = 0;
    std::size_t global_io_count_ = 0;
    mutable std::mutex global_mutex_;
    std::condition_variable cpu_cv_;
    std::condition_variable io_cv_;
    std::condition_variable idle_cv_;

    // 控制标志
    std::atomic<bool> stopped_{false};
    std::atomic<bool> drain_aborted_{false};
    std::atomic<std::size_t> active_count_{0};
    std::atomic<std::size_t> active_cpu_count_{0};
    std::atomic<std::size_t> active_io_count_{0};
    std::atomic<std::size_t> pending_count_{0};  ///< 全局队列 + 所有本地队列中未完成的任务数

    // 统计
    std::atomic<std::size_t> submitted_{0};
    std::atomic<std::size_t> completed_{0};
    std::atomic<std::size_t> failed_{0};
    std::atomic<std::size_t> rejected_{0};
    std::atomic<std::size_t> timed_out_{0};
    std::atomic<std::size_t> steal_attempts_{0};
    std::atomic<std::size_t> steal_successes_{0};

    // 随机数（work stealing victim 选择）
    std::mt19937 rng_;
    std::mutex rng_mutex_;
};

// =============================================================================
// submit_impl 模板实现（放头文件以保证编译可见性）
// =============================================================================

template <typename F, typename... Args>
auto ThreadPool::submit_impl(TaskKind kind, TaskPriority priority, F&& fn,
                             Args&&... args) -> std::future<decltype(fn(args...))> {
    using ReturnType = decltype(fn(args...));

    // 打包
    auto packaged = std::make_shared<std::packaged_task<ReturnType()>>(
        std::bind(std::forward<F>(fn), std::forward<Args>(args)...));
    auto future = packaged->get_future();

    TaskFunction wrapper = [packaged]() mutable { (*packaged)(); };

    if (!enqueue(kind, priority, std::move(wrapper))) {
        // 入队失败（池满/关闭）→ 返回无效 future。
        // 调用方应检查 future.valid() 或 try-catch future.get()。
        // M06 将实现更细粒度的拒绝策略（BlockCaller/DiscardOldest/ThrowInCaller）。
        return std::future<ReturnType>();  // 无效 future
    }

    return future;
}

}  // namespace concurrency
}  // namespace openocean
