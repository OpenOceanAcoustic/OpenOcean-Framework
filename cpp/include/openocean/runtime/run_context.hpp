#pragma once
/// @file run_context.hpp
/// @brief RunContext — 单次运行的上下文，聚合所有基础设施对象。
///
/// RunContext 是基础设施层向领域层暴露的最关键接口（来自设计评审 §15 对象关系图）：
/// @code
///   RunContext
///     → MemoryPool / ObjectPool
///     → ResourceManager
///     → CacheStore / FingerprintBuilder
///     → DiagnosticSink / Logger
///     → CancellationToken
/// @endcode

#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/diagnostics/diagnostic_sink.hpp"
#include "openocean/logging/logger.hpp"
#include "openocean/memory/object_pool.hpp"
#include "openocean/memory/memory_budget.hpp"
#include "openocean/resource/resource_manager.hpp"
#include "openocean/runtime/task.hpp"

#include <memory>
#include <string>

// 前向声明（缓存接口在 Phase 3 中已定义）
namespace openocean {
namespace cache {
    class CacheStore;
}
}

namespace openocean {
namespace runtime {

/// @brief 单次运行的上下文环境。
///
/// 持有所有基础设施对象的引用，线程安全。
/// 在 DAGExecutor::run() 调用开始时创建，在运行结束时销毁。
class RunContext {
public:
    /// @brief 用 Run ID 和工作流名构造。
    RunContext(std::string run_id, std::string workflow_name);

    // 禁止拷贝和移动（被 DAGExecutor 独占）
    RunContext(const RunContext&) = delete;
    RunContext& operator=(const RunContext&) = delete;
    RunContext(RunContext&&) = delete;
    RunContext& operator=(RunContext&&) = delete;

    ~RunContext();

    // -------------------------------------------------------------------------
    // 基础设施对象访问
    // -------------------------------------------------------------------------

    /// @brief 任务对象池（用于 Task 对象的复用）。
    [[nodiscard]] memory::ObjectPool<runtime::Task>& task_pool();

    /// @brief 资源管理器（临时目录、文件句柄等）。
    [[nodiscard]] resource::ResourceManager& resource_manager();

    /// @brief 诊断收集器（运行时错误和警告）。
    [[nodiscard]] diagnostics::DiagnosticSink& diagnostic_sink();

    /// @brief 日志记录器。
    [[nodiscard]] logging::Logger& logger();

    /// @brief 缓存存储（如果已配置）。
    [[nodiscard]] cache::CacheStore* cache_store() noexcept { return cache_store_; }
    void set_cache_store(cache::CacheStore* store) noexcept { cache_store_ = store; }

    // -------------------------------------------------------------------------
    // 运行控制
    // -------------------------------------------------------------------------

    /// @brief 取消令牌（只读）。
    [[nodiscard]] concurrency::CancellationToken cancellation_token() const noexcept {
        return cancel_source_.token();
    }

    /// @brief 请求取消本次运行。
    void request_cancel() noexcept { cancel_source_.cancel(); }

    // -------------------------------------------------------------------------
    // 运行信息
    // -------------------------------------------------------------------------

    [[nodiscard]] const std::string& run_id() const noexcept { return run_id_; }
    [[nodiscard]] const std::string& workflow_name() const noexcept { return workflow_name_; }

private:
    std::string run_id_;
    std::string workflow_name_;

    // 基础设施对象（由 RunContext 拥有）
    memory::ObjectPool<Task> task_pool_;
    resource::ResourceManager resource_manager_;
    diagnostics::DiagnosticSink diagnostic_sink_;
    logging::Logger logger_;
    cache::CacheStore* cache_store_ = nullptr;  // 外部注入，非拥有

    // 取消控制
    concurrency::CancellationTokenSource cancel_source_;
};

}  // namespace runtime
}  // namespace openocean
