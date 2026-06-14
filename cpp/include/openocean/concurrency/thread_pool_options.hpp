#pragma once
/// @file thread_pool_options.hpp
/// @brief ThreadPool 完整配置 — 工业级线程池的所有可调参数。
///
/// 设计参考：
///   - Java ThreadPoolExecutor (core/max pool, keepAlive, rejected policies)
///   - folly::ThreadPoolExecutor (per-worker queues, work stealing)
///   - tokio runtime (separate blocking pool)
///   - P0443 C++ Executors proposal (scheduler properties)

#include <chrono>
#include <cstddef>
#include <string>

namespace openocean {
namespace concurrency {

// =============================================================================
// TaskPriority
// =============================================================================

enum class TaskPriority : int {
    kLow    = 0,
    kNormal = 1,
    kHigh   = 2,
    kCritical = 3,  ///< 关键路径任务（如取消信号传播）
};

// =============================================================================
// RejectedPolicy — 队列满时的行为
// =============================================================================

enum class RejectedPolicy : int {
    kReturnError = 0,   ///< submit() 返回错误 / 空 future
    kBlockCaller = 1,   ///< 阻塞等待队列有空位
    kThrowInCaller = 2, ///< 在调用方线程直接执行（背压传播）
    kDiscardOldest = 3, ///< 丢弃队列中最旧的低优先级任务
};

// =============================================================================
// TaskKind — 区分 CPU / IO / 混合任务
// =============================================================================

enum class TaskKind : int {
    kCpuBound = 0,   ///< CPU 密集型（信号合成、矩阵运算）
    kIoBound  = 1,   ///< IO 等待型（文件读写、外部进程）
    kDefault  = 0,   ///< 默认 = CPU
};

// =============================================================================
// ThreadPoolOptions
// =============================================================================

struct ThreadPoolOptions {
    // -------------------------------------------------------------------------
    // 线程数
    // -------------------------------------------------------------------------

    /// @brief CPU worker 线程数（0 = 自动检测 hardware_concurrency）。
    std::size_t num_workers = 0;

    /// @brief IO worker 线程数（0 = 自动分配为 workers/4，至少 1）。
    /// IO workers 不参与 work stealing，专门等待阻塞 I/O 完成。
    std::size_t num_io_workers = 0;

    /// @brief 每个 worker 的本地队列容量（0 = 无限制）。
    /// 本地队列满后任务进入全局队列。
    std::size_t local_queue_size = 256;

    // -------------------------------------------------------------------------
    // 全局队列
    // -------------------------------------------------------------------------

    /// @brief 全局队列最大长度（0 = 无限制）。
    /// 超过后按 rejected_policy 处理。
    std::size_t max_global_queue_size = 4096;

    // -------------------------------------------------------------------------
    // 工作窃取
    // -------------------------------------------------------------------------

    /// @brief 是否启用 work stealing（idle worker 从 busy worker 窃取任务）。
    bool enable_work_stealing = true;

    /// @brief work stealing 时每次尝试窃取的任务数。
    std::size_t steal_batch_size = 1;

    // -------------------------------------------------------------------------
    // 生命周期
    // -------------------------------------------------------------------------

    /// @brief 优雅关闭超时（0 = 永不超时，等待所有任务完成）。
    /// 超时后剩余任务不再执行，强制退出。
    std::chrono::milliseconds shutdown_timeout{0};

    /// @brief 单个任务执行超时（0 = 无限制）。
    /// 超时后任务被标记为失败，worker 继续处理下一个。
    std::chrono::milliseconds task_timeout{0};

    // -------------------------------------------------------------------------
    // 背压策略
    // -------------------------------------------------------------------------

    /// @brief 队列满时的行为。
    RejectedPolicy rejected_policy = RejectedPolicy::kReturnError;

    // -------------------------------------------------------------------------
    // 调试
    // -------------------------------------------------------------------------

    /// @brief worker 线程名前缀（平台支持时生效）。
    /// 实际线程名格式："<prefix>-cpu-<N>" / "<prefix>-io-<N>"
    std::string thread_name_prefix = "oo-worker";

    /// @brief 是否启用详细统计（有轻微性能开销）。
    bool enable_detailed_stats = false;
};

}  // namespace concurrency
}  // namespace openocean
