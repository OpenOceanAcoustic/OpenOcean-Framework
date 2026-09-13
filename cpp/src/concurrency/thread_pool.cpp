/// @file thread_pool.cpp
/// @brief ThreadPool 工业级实现 — 本地队列 + work stealing + IO 分离。
///
/// 线程模型：
///   - CPU workers：N 个线程，每个有独立的本地 MPMC 队列。
///     - 优先从本地队列取任务（无锁 pop_back）。
///     - 本地队列空 → 尝试从全局队列取。
///     - 全局队列空 → 尝试 work stealing（随机 victim 本地队列）。
///     - 全部空 → 阻塞等待。
///   - IO workers：M 个线程，共享全局队列中的 IO 任务。
///     - 不参与 work stealing。
///     - 不处理 CPU 任务。

#include "openocean/concurrency/thread_pool.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <processthreadsapi.h>
#else
#include <pthread.h>
#endif

namespace openocean {
namespace concurrency {

namespace {
constexpr std::size_t kNoWorker = std::numeric_limits<std::size_t>::max();
thread_local const ThreadPool* tls_current_pool = nullptr;
thread_local std::size_t tls_current_worker_id = kNoWorker;

class WorkerScope {
public:
    WorkerScope(const ThreadPool* pool, std::size_t worker_id) noexcept
        : previous_pool_(tls_current_pool)
        , previous_worker_id_(tls_current_worker_id) {
        tls_current_pool = pool;
        tls_current_worker_id = worker_id;
    }

    ~WorkerScope() {
        tls_current_pool = previous_pool_;
        tls_current_worker_id = previous_worker_id_;
    }

private:
    const ThreadPool* previous_pool_;
    std::size_t previous_worker_id_;
};
}  // namespace

// =============================================================================
// 线程命名（跨平台）
// =============================================================================

void ThreadPool::set_thread_name(const std::string& name) {
#ifdef _WIN32
    // Resolve the optional API at runtime so older supported hosts still load.
    using SetDescription = HRESULT (WINAPI*)(HANDLE, PCWSTR);
    const auto kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel == nullptr) return;
    const auto address = GetProcAddress(kernel, "SetThreadDescription");
    if (address == nullptr) return;
    const auto set_description = reinterpret_cast<SetDescription>(address);
    const std::wstring wide_name(name.begin(), name.end());
    const auto result = set_description(GetCurrentThread(), wide_name.c_str());
    if (FAILED(result)) return; // Naming is optional observability, never an execution failure.
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());
#else
    // 不支持线程命名的平台：静默忽略
    (void)name;
#endif
}

// =============================================================================
// 构造
// =============================================================================

ThreadPool::ThreadPool(ThreadPoolOptions options)
    : options_(std::move(options))
    , rng_(std::random_device{}())
{
    // 自动检测 worker 数
    if (options_.num_workers == 0) {
        auto hw = std::thread::hardware_concurrency();
        options_.num_workers = std::max(hw, 2U) - 1;  // 留一个核给 OS
        if (options_.num_workers < 1) options_.num_workers = 1;
        if (options_.num_workers > 8) options_.num_workers = 8;  // 上限保护
    }
    if (options_.num_io_workers == 0) {
        options_.num_io_workers = std::max(options_.num_workers / 4, static_cast<std::size_t>(2));
    }

    std::size_t cpu_n = options_.num_workers;
    std::size_t io_n  = options_.num_io_workers;

    // 预分配
    local_queues_.resize(cpu_n);
    cpu_workers_.reserve(cpu_n);
    io_workers_.reserve(io_n);

    // 启动 CPU workers
    for (std::size_t i = 0; i < cpu_n; ++i) {
        cpu_workers_.emplace_back(&ThreadPool::cpu_worker_loop, this, i);
    }

    // 启动 IO workers
    for (std::size_t i = 0; i < io_n; ++i) {
        io_workers_.emplace_back(&ThreadPool::io_worker_loop, this, i);
    }

    pending_count_.store(0, std::memory_order_release);
}

// =============================================================================
// 析构 — 保证优雅退出
// =============================================================================

ThreadPool::~ThreadPool() {
    // 默认 drain 策略：等待所有已入队任务完成
    shutdown(options_.shutdown_timeout);
}

// =============================================================================
// shutdown — 优雅关闭
// =============================================================================

void ThreadPool::shutdown(std::chrono::milliseconds drain_timeout) {
    // 1. 停止接受新任务
    request_stop();

    // 2. 尝试 drain 所有排队任务
    const bool drained = wait_idle(drain_timeout);
    if (!drained && drain_timeout.count() > 0) {
        drain_aborted_.store(true, std::memory_order_release);
        const auto discarded = discard_queued_tasks();
        timed_out_.fetch_add(discarded, std::memory_order_relaxed);
        notify_idle_if_idle();
    }

    // 3. 唤醒所有等待的 worker（即使 drain 超时也要通知）
    cpu_cv_.notify_all();
    io_cv_.notify_all();

    // 4. 加入所有线程
    for (auto& w : cpu_workers_) {
        if (w.joinable()) w.join();
    }
    for (auto& w : io_workers_) {
        if (w.joinable()) w.join();
    }

    // 5. 清理剩余任务（drain 超时后丢弃）
    {
        std::lock_guard<std::mutex> lock(global_mutex_);
        while (!global_queue_.empty()) global_queue_.pop();
        global_cpu_count_ = 0;
        global_io_count_ = 0;
    }
    for (auto& lq : local_queues_) {
        std::lock_guard<std::mutex> lock(lq.mutex);
        lq.tasks.clear();
        lq.size.store(0, std::memory_order_release);
    }
    pending_count_.store(0, std::memory_order_release);
}

// =============================================================================
// request_stop / wait_idle
// =============================================================================

void ThreadPool::request_stop() {
    stopped_.store(true, std::memory_order_release);
    cpu_cv_.notify_all();
    io_cv_.notify_all();
    notify_idle_if_idle();
}

bool ThreadPool::wait_idle(std::chrono::milliseconds timeout) {
    auto deadline = now() + timeout;

    // 快速路径：已经没有待处理任务
    if (pending_count_.load(std::memory_order_acquire) == 0
        && active_count_.load(std::memory_order_acquire) == 0) {
        return true;
    }

    std::unique_lock<std::mutex> lock(global_mutex_);
    if (timeout.count() == 0) {
        // 无超时：无限等待
        idle_cv_.wait(lock, [this] {
            return pending_count_.load(std::memory_order_acquire) == 0
                && active_count_.load(std::memory_order_acquire) == 0;
        });
        return true;
    }

    return idle_cv_.wait_until(lock, deadline, [this] {
        return pending_count_.load(std::memory_order_acquire) == 0
            && active_count_.load(std::memory_order_acquire) == 0;
    });
}

// =============================================================================
// enqueue — 核心入队逻辑
// =============================================================================

void ThreadPool::notify_idle_if_idle() noexcept {
    if (pending_count_.load(std::memory_order_acquire) == 0
        && active_count_.load(std::memory_order_acquire) == 0) {
        idle_cv_.notify_all();
    }
}

void ThreadPool::rollback_pending_submission() noexcept {
    auto current = pending_count_.load(std::memory_order_acquire);
    while (current > 0) {
        if (pending_count_.compare_exchange_weak(current,
                                                 current - 1,
                                                 std::memory_order_acq_rel,
                                                 std::memory_order_acquire)) {
            break;
        }
    }
    notify_idle_if_idle();
}

bool ThreadPool::has_stealable_cpu_work(std::size_t thief_id) const noexcept {
    for (std::size_t i = 0; i < local_queues_.size(); ++i) {
        if (i == thief_id) continue;
        if (local_queues_[i].size.load(std::memory_order_acquire) > 0) return true;
    }
    return false;
}

std::size_t ThreadPool::discard_queued_tasks() {
    std::size_t discarded = 0;
    {
        std::lock_guard<std::mutex> lock(global_mutex_);
        discarded += global_queue_.size();
        while (!global_queue_.empty()) global_queue_.pop();
        global_cpu_count_ = 0;
        global_io_count_ = 0;
    }
    for (auto& lq : local_queues_) {
        std::lock_guard<std::mutex> lock(lq.mutex);
        discarded += lq.tasks.size();
        lq.tasks.clear();
        lq.size.store(0, std::memory_order_release);
    }

    const auto pending = pending_count_.load(std::memory_order_acquire);
    const auto active = active_count_.load(std::memory_order_acquire);
    const auto queued_upper_bound = pending > active ? pending - active : 0;
    discarded = std::min(discarded, queued_upper_bound);
    while (discarded > 0) {
        auto current = pending_count_.load(std::memory_order_acquire);
        const auto active_now = active_count_.load(std::memory_order_acquire);
        const auto queued_now = current > active_now ? current - active_now : 0;
        const auto decrement = std::min(discarded, queued_now);
        if (decrement == 0) break;
        if (pending_count_.compare_exchange_weak(current,
                                                 current - decrement,
                                                 std::memory_order_acq_rel,
                                                 std::memory_order_acquire)) {
            discarded = decrement;
            break;
        }
    }
    cpu_cv_.notify_all();
    io_cv_.notify_all();
    return discarded;
}

bool ThreadPool::enqueue(TaskKind kind, TaskPriority priority, TaskFunction fn) {
    if (!fn || stopped_.load(std::memory_order_acquire)
        || drain_aborted_.load(std::memory_order_acquire)) {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    TaskEntry entry{kind, priority, std::move(fn), now()};
    bool is_io = (kind == TaskKind::kIoBound);

    // 增加待处理计数
    pending_count_.fetch_add(1, std::memory_order_release);

    if (stopped_.load(std::memory_order_acquire)
        || drain_aborted_.load(std::memory_order_acquire)) {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        rollback_pending_submission();
        return false;
    }

    // --- 尝试放入本地队列（仅 CPU 任务） ---
    if (!is_io && tls_current_pool == this && tls_current_worker_id < cpu_workers_.size()) {
        auto& lq = local_queues_[tls_current_worker_id];
        std::size_t cur_size = lq.size.load(std::memory_order_relaxed);

        if (options_.local_queue_size == 0
            || cur_size < options_.local_queue_size) {
            {
                std::lock_guard<std::mutex> lock(lq.mutex);
                if (stopped_.load(std::memory_order_acquire)
                    || drain_aborted_.load(std::memory_order_acquire)) {
                    rejected_.fetch_add(1, std::memory_order_relaxed);
                    rollback_pending_submission();
                    return false;
                }
                lq.tasks.push_back(std::move(entry));
            }
            lq.size.fetch_add(1, std::memory_order_release);
            submitted_.fetch_add(1, std::memory_order_relaxed);
            cpu_cv_.notify_one();  // 允许空闲 CPU worker 醒来窃取本地队列任务
            return true;
        }
        // 本地队列满 → 走全局队列
    }

    // --- 全局队列 ---
    {
        std::lock_guard<std::mutex> lock(global_mutex_);

        if (stopped_.load(std::memory_order_acquire)
            || drain_aborted_.load(std::memory_order_acquire)) {
            rejected_.fetch_add(1, std::memory_order_relaxed);
            rollback_pending_submission();
            return false;
        }

        if (options_.max_global_queue_size > 0
            && global_queue_.size() >= options_.max_global_queue_size) {

            // 拒绝策略
            switch (options_.rejected_policy) {
            case RejectedPolicy::kReturnError:
                rejected_.fetch_add(1, std::memory_order_relaxed);
                rollback_pending_submission();
                return false;

            case RejectedPolicy::kDiscardOldest:
                // 丢弃队列中最旧的低优先级任务
                if (!global_queue_.empty()) {
                    // 注意：std::priority_queue 不支持删最旧，改为用 deque
                    // 目前简化：直接拒绝
                }
                rejected_.fetch_add(1, std::memory_order_relaxed);
                rollback_pending_submission();
                return false;

            case RejectedPolicy::kBlockCaller:
            case RejectedPolicy::kThrowInCaller:
                // 无法在 enqueue 内 throw（模板调用方在 submit 中处理）
                rejected_.fetch_add(1, std::memory_order_relaxed);
                rollback_pending_submission();
                return false;
            }
        }

        if (is_io) {
            ++global_io_count_;
        } else {
            ++global_cpu_count_;
        }
        global_queue_.push(std::move(entry));
    }

    submitted_.fetch_add(1, std::memory_order_relaxed);
    if (is_io) {
        io_cv_.notify_one();
    } else {
        cpu_cv_.notify_one();
    }
    return true;
}

// =============================================================================
// submit_detached
// =============================================================================

bool ThreadPool::submit_detached(TaskPriority priority, TaskFunction fn) {
    return enqueue(TaskKind::kCpuBound, priority, std::move(fn));
}

bool ThreadPool::submit_io_detached(TaskPriority priority, TaskFunction fn) {
    return enqueue(TaskKind::kIoBound, priority, std::move(fn));
}

// =============================================================================
// submit_cancellable
// =============================================================================

bool ThreadPool::submit_cancellable(TaskPriority priority,
                                     TaskFunction fn,
                                     CancellationToken token) {
    if (token.is_cancelled()) return false;  // 已取消，直接跳过

    auto wrapper = [fn = std::move(fn), token = std::move(token)]() mutable {
        if (!token.is_cancelled()) {
            fn();
        }
    };
    return enqueue(TaskKind::kCpuBound, priority, std::move(wrapper));
}

// =============================================================================
// execute_task — 安全执行单个任务
// =============================================================================

void ThreadPool::execute_task(const TaskEntry& entry) {
    // 注：硬超时不属于 ThreadPool 职责。
    // 对于需要超时强杀的外部进程，应使用 ProcessRunner（M08 Command Runtime）。
    // ThreadPool 仅负责 C++ callable 的安全调度，不强杀线程。

    active_count_.fetch_add(1, std::memory_order_release);
    auto& active_by_kind = entry.kind == TaskKind::kIoBound ? active_io_count_ : active_cpu_count_;
    active_by_kind.fetch_add(1, std::memory_order_release);

    if (entry.function) {
        try {
            entry.function();
            completed_.fetch_add(1, std::memory_order_relaxed);
        } catch (...) {
            failed_.fetch_add(1, std::memory_order_relaxed);
            // 吞掉异常 — 绝不传播到 worker 线程外
        }
    }

    active_by_kind.fetch_sub(1, std::memory_order_release);
    active_count_.fetch_sub(1, std::memory_order_release);
    auto remaining = pending_count_.fetch_sub(1, std::memory_order_release) - 1;

    // 最后一个任务完成 → 通知 wait_idle()
    if (remaining == 0 && active_count_.load(std::memory_order_acquire) == 0) {
        idle_cv_.notify_all();
    }
}

// =============================================================================
// cpu_worker_loop — CPU Worker 主循环
// =============================================================================

void ThreadPool::cpu_worker_loop(std::size_t worker_id) {
    set_thread_name(options_.thread_name_prefix + "-cpu-" + std::to_string(worker_id));
    WorkerScope worker_scope(this, worker_id);

    auto& local_q = local_queues_[worker_id];

    while (true) {
        if (stopped_.load(std::memory_order_acquire)
            && drain_aborted_.load(std::memory_order_acquire)) {
            return;
        }

        std::optional<TaskEntry> task;

        // --- 优先级 1: 本地队列（无锁 pop_back） ---
        {
            std::lock_guard<std::mutex> lock(local_q.mutex);
            if (!local_q.tasks.empty()) {
                task = std::move(local_q.tasks.back());
                local_q.tasks.pop_back();
                local_q.size.fetch_sub(1, std::memory_order_release);
            }
        }

        // --- 优先级 2: 全局队列 ---
        if (!task) {
            std::unique_lock<std::mutex> lock(global_mutex_);
            task = pop_global_task_locked(TaskKind::kCpuBound);
        }

        // --- 优先级 3: Work stealing ---
        if (!task && options_.enable_work_stealing && cpu_workers_.size() > 1) {
            task = steal_task(worker_id);
        }

        // --- 优先级 4: 阻塞等待 ---
        if (!task) {
            std::unique_lock<std::mutex> lock(global_mutex_);
            cpu_cv_.wait_for(lock, std::chrono::milliseconds(10), [this, &local_q, worker_id] {
                return stopped_.load(std::memory_order_acquire)
                    || global_cpu_count_ > 0
                    || local_q.size.load(std::memory_order_relaxed) > 0
                    || has_stealable_cpu_work(worker_id);
            });

            if (stopped_.load(std::memory_order_acquire)) {
                if (drain_aborted_.load(std::memory_order_acquire)) return;
                // 停止前最后检查一次本地队列是否有遗留任务
                std::lock_guard<std::mutex> ll(local_q.mutex);
                if (local_q.tasks.empty() && global_cpu_count_ == 0
                    && !has_stealable_cpu_work(worker_id)) {
                    return;  // 无任务 → 退出
                }
                // 还有任务 → 继续执行（drain）
                continue;
            }
            continue;  // 重新进入循环取任务
        }

        // --- 执行任务 ---
        execute_task(*task);
    }
}

// =============================================================================
// io_worker_loop — IO Worker 主循环
// =============================================================================

void ThreadPool::io_worker_loop(std::size_t worker_id) {
    set_thread_name(options_.thread_name_prefix + "-io-" + std::to_string(worker_id));

    while (true) {
        if (stopped_.load(std::memory_order_acquire)
            && drain_aborted_.load(std::memory_order_acquire)) {
            return;
        }

        // IO worker 只从全局队列取任务（不参与 work stealing）
        std::optional<TaskEntry> task;

        {
            std::unique_lock<std::mutex> lock(global_mutex_);
            io_cv_.wait_for(lock, std::chrono::milliseconds(10), [this] {
                return stopped_.load(std::memory_order_acquire)
                    || global_io_count_ > 0;
            });

            if (stopped_.load(std::memory_order_acquire)) {
                if (drain_aborted_.load(std::memory_order_acquire)) return;
                if (global_io_count_ == 0) return;
                // drain
            }

            task = pop_global_task_locked(TaskKind::kIoBound);
        }

        if (task) {
            execute_task(*task);
        }
    }
}

// =============================================================================
// steal_task — 从随机 victim 窃取任务
// =============================================================================

std::optional<ThreadPool::TaskEntry> ThreadPool::steal_task(std::size_t thief_id) {
    steal_attempts_.fetch_add(1, std::memory_order_relaxed);

    if (cpu_workers_.size() <= 1) return std::nullopt;

    // 随机选择 victim（排除自己）
    std::size_t victim;
    {
        std::lock_guard<std::mutex> lock(rng_mutex_);
        std::uniform_int_distribution<std::size_t> dist(0, cpu_workers_.size() - 2);
        victim = dist(rng_);
        if (victim >= thief_id) ++victim;  // 跳过自己
    }

    auto& victim_q = local_queues_[victim];

    // 从 victim 的本地队列头部窃取（FIFO 端 = front）
    std::lock_guard<std::mutex> lock(victim_q.mutex);
    if (victim_q.tasks.empty()) return std::nullopt;

    auto task = std::move(victim_q.tasks.front());
    victim_q.tasks.pop_front();
    victim_q.size.fetch_sub(1, std::memory_order_release);
    victim_q.steals_to.fetch_add(1, std::memory_order_relaxed);

    steal_successes_.fetch_add(1, std::memory_order_relaxed);
    return task;
}

std::optional<ThreadPool::TaskEntry> ThreadPool::pop_global_task_locked(TaskKind kind) {
    std::vector<TaskEntry> skipped;
    std::optional<TaskEntry> selected;

    while (!global_queue_.empty()) {
        auto candidate = global_queue_.top();
        global_queue_.pop();
        if (candidate.kind == kind) {
            selected = std::move(candidate);
            if (kind == TaskKind::kIoBound) {
                assert(global_io_count_ > 0);
                --global_io_count_;
            } else {
                assert(global_cpu_count_ > 0);
                --global_cpu_count_;
            }
            break;
        }
        skipped.push_back(std::move(candidate));
    }

    for (auto& entry : skipped) {
        global_queue_.push(std::move(entry));
    }

    return selected;
}

// =============================================================================
// stats
// =============================================================================

ThreadPoolStats ThreadPool::stats() const noexcept {
    ThreadPoolStats s;
    s.tasks_submitted    = submitted_.load(std::memory_order_relaxed);
    s.tasks_completed    = completed_.load(std::memory_order_relaxed);
    s.tasks_failed       = failed_.load(std::memory_order_relaxed);
    s.tasks_rejected     = rejected_.load(std::memory_order_relaxed);
    s.tasks_timed_out    = timed_out_.load(std::memory_order_relaxed);
    s.cpu_workers        = cpu_workers_.size();
    s.io_workers         = io_workers_.size();
    s.active_cpu_workers = active_cpu_count_.load(std::memory_order_relaxed);
    s.active_io_workers  = active_io_count_.load(std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(global_mutex_);
        s.global_queue_size = global_queue_.size();
    }

    std::size_t local_total = 0;
    for (auto& lq : local_queues_) {
        local_total += lq.size.load(std::memory_order_relaxed);
    }
    s.total_local_queue_size = local_total;

    s.steal_attempts = steal_attempts_.load(std::memory_order_relaxed);
    s.steal_successes = steal_successes_.load(std::memory_order_relaxed);

    return s;
}

}  // namespace concurrency
}  // namespace openocean
