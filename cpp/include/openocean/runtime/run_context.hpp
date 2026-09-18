#pragma once
/// @file run_context.hpp
/// @brief RunContext — 单次运行的上下文，聚合所有基础设施对象。
///
/// 基础设施层向领域层暴露的最关键接口（来自设计评审 §15 对象关系图）。
///
/// P0 修复（第三轮审计）：
///   - 新增 thread_pool() / set_thread_pool()（DAGExecutor 不再本地创建线程池）。
///   - EventSink 回调（任务生命周期事件写入 provenance）。
///
/// @code
///   RunContext
///     → ThreadPool / ObjectPool / MemoryPool
///     → ResourceManager
///     → CacheStore
///     → DiagnosticSink / Logger
///     → CancellationToken
/// @endcode

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "openocean/base/status.hpp"
#include "openocean/cache/cache_key.hpp"
#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/concurrency/pause_token.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/diagnostics/diagnostic_sink.hpp"
#include "openocean/logging/logger.hpp"
#include "openocean/memory/buffer_budget.hpp"
#include "openocean/memory/memory_budget.hpp"
#include "openocean/memory/object_pool.hpp"
#include "openocean/resource/resource_manager.hpp"
#include "openocean/runtime/execution_event.hpp"
#include "openocean/runtime/run_control.hpp"
#include "openocean/runtime/runtime_addresses.hpp"
#include "openocean/runtime/task.hpp"
#include "openocean/trace/trace_recorder.hpp"

// 前向声明
namespace openocean {
namespace concurrency {
class ThreadPool;
}
namespace cache {
class CacheStore;
}
}  // namespace openocean

namespace openocean {
namespace runtime {

class ContextAddress;

enum class RunLifecycleState : std::uint8_t {
    kRunning = 0,
    kPausing,
    kPaused,
    kResuming,
    kCancelling,
    kCompleted,
    kFailed,
};

struct DataInputBinding {
    std::string target_pin_id;
    std::string source_node_id;
    std::string source_pin_id;
    std::string schema_id;
    std::string source_type_id;
    std::string target_type_id;
};

struct ResumeCheckpoint {
    std::string checkpoint_id;
    std::string source_run_id;
    std::string source_snapshot_path;
    std::vector<std::string> completed_nodes;
    std::vector<std::string> pending_nodes;
    std::string hybrid_checkpoint_json;
    std::string hybrid_checkpoint_digest;
    std::map<std::string, std::string> language_checkpoints{};
    // Frozen, validated observation records; never used to schedule or skip work.
    std::optional<nlohmann::json> nested_snapshot_records{};
    // Legacy external checkpoint DTO only; mutually exclusive with the object value.
    std::string nested_snapshot_records_json{};
};

/// @brief 单次运行的上下文环境。
class RunContext {
public:
    /// @brief EventSink：DAGExecutor 在任务生命周期变更时回调。
    using EventSink = std::function<void(const ExecutionEvent&)>;
    using DataPayload = std::vector<std::uint8_t>;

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

    // -- 调度 --
    [[nodiscard]] concurrency::ThreadPool* thread_pool() noexcept { return thread_pool_; }
    void set_thread_pool(concurrency::ThreadPool* pool) noexcept { thread_pool_ = pool; }

    // -- 内存 --
    [[nodiscard]] memory::ObjectPool<runtime::Task>& task_pool();

    // -- 资源 --
    [[nodiscard]] resource::ResourceManager& resource_manager();
    void set_resource_manager(resource::ResourceManager* manager) noexcept {
        external_resource_manager_ = manager;
    }

    // -- 诊断/日志 --
    [[nodiscard]] diagnostics::DiagnosticSink& diagnostic_sink();
    [[nodiscard]] logging::Logger& logger();

    // -- 缓存 --
    [[nodiscard]] cache::CacheStore* cache_store() noexcept { return cache_store_; }
    void set_cache_store(cache::CacheStore* store) noexcept { cache_store_ = store; }

    // -- 事件 --
    [[nodiscard]] const EventSink& event_sink() const noexcept { return event_sink_; }
    void set_event_sink(EventSink sink) noexcept {
        std::lock_guard<std::mutex> lock(event_mutex_);
        event_sink_ = std::move(sink);
    }

    /// @brief 便捷：发出一个执行事件（如果已设置 event_sink）。
    ///
    /// EventSink 由 Runtime 串行调用，避免并行 DAG 分支同时写入 UI/CLI/provenance
    /// 收集器。sink 异常不会传播回调度线程，否则可能导致任务无法 mark_completed。
    void emit_event(const ExecutionEvent& event) const noexcept;
    [[nodiscard]] Status record_trace_event(trace::TraceEvent event) const noexcept;

    void set_trace_recorder(std::shared_ptr<trace::TraceRecorder> recorder) noexcept;
    [[nodiscard]] std::shared_ptr<trace::TraceRecorder> shared_trace_recorder() const noexcept;
    [[nodiscard]] bool trace_enabled() const noexcept;
    [[nodiscard]] Status finalize_trace() noexcept;
    [[nodiscard]] std::optional<trace::TraceSummary> trace_summary() const;
    [[nodiscard]] Status last_trace_status() const;

    void set_debug_controller(std::shared_ptr<debug::DebugController> controller) noexcept {
        debug_controller_ = std::move(controller);
    }
    [[nodiscard]] std::shared_ptr<debug::DebugController> debug_controller() const noexcept {
        return debug_controller_;
    }

    [[nodiscard]] Status publish_data_batch(std::map<DataAddress, DataPayload> entries,
                                            bool reject_cancelled = false);

    // -- 运行期 canonical 数据通道 --
    void put_data(const std::string& node_id, const std::string& pin_id,
                  const std::string& schema_id, const std::string& type_id, DataPayload payload);
    void put_data(const ContextAddress& context, const std::string& node_id,
                  const std::string& pin_id, const std::string& schema_id,
                  const std::string& type_id, DataPayload payload);
    [[nodiscard]] bool has_data(const std::string& node_id, const std::string& pin_id,
                                const std::string& schema_id, const std::string& type_id) const;
    [[nodiscard]] bool has_data(const ContextAddress& context, const std::string& node_id,
                                const std::string& pin_id, const std::string& schema_id,
                                const std::string& type_id) const;
    [[nodiscard]] DataPayload get_data(const std::string& node_id, const std::string& pin_id,
                                       const std::string& schema_id,
                                       const std::string& type_id) const;
    [[nodiscard]] DataPayload get_data(const ContextAddress& context, const std::string& node_id,
                                       const std::string& pin_id, const std::string& schema_id,
                                       const std::string& type_id) const;
    // Remove only payloads owned by the named nodes, across all scoped contexts.
    // Used to roll back callable-local data without replacing unrelated writes.
    void erase_node_data(const std::vector<std::string>& node_ids);
    // Roll back selected output ports while retaining inputs for diagnostics.
    void erase_endpoint_data(const std::vector<Endpoint>& endpoints);
    void inherit_inline_budget(const RunContext& parent);
    [[nodiscard]] Status import_data(const RunContext& source, const DataAddress& from,
                                     const DataAddress& to);
    using DataView = std::shared_ptr<const DataPayload>;
    void set_inline_budget(std::shared_ptr<memory::BufferBudget> budget);
    [[nodiscard]] DataView get_data_view(const DataAddress& address) const;
    [[nodiscard]] Status share_data(const DataAddress& source, const DataAddress& target);
    [[nodiscard]] Result<DataPayload> find_endpoint_data(const Endpoint& endpoint,
                                                         std::string_view schema_id,
                                                         std::string_view type_id) const;
    [[nodiscard]] std::map<DataAddress, DataPayload> checkpoint_data() const;
    [[nodiscard]] std::map<DataAddress, DataPayload> checkpoint_node_data(
        const std::vector<std::string>& node_ids) const;
    [[nodiscard]] Status restore_node_checkpoint_data(
        const std::vector<std::string>& node_ids,
        std::map<DataAddress, DataPayload> entries) noexcept;
    [[nodiscard]] Status restore_checkpoint_data(
        std::map<DataAddress, DataPayload> entries) noexcept;
    void set_data_input_bindings(const std::string& node_id,
                                 std::vector<DataInputBinding> bindings);
    [[nodiscard]] std::vector<DataInputBinding> data_input_bindings(
        const std::string& node_id) const;
    void clear_data_input_bindings();
    void erase_data_input_bindings(const std::vector<std::string>& node_ids);
    void set_fixed_node_payload(const std::string& node_id, DataPayload payload);
    [[nodiscard]] std::optional<DataPayload> fixed_node_payload(const std::string& node_id) const;
    void erase_fixed_node_payloads(const std::vector<std::string>& node_ids);

    // -- M10 cache hook 占位：M06 可用 fake cache 决策验证事件/统计语义 --
    void mark_cached_node(std::string node_id);
    [[nodiscard]] bool is_cached_node(const std::string& node_id) const;
    void set_cache_key(std::string node_id, cache::CacheKey key);
    [[nodiscard]] std::optional<cache::CacheKey> cache_key_for_node(
        const std::string& node_id) const;
    void clear_cache_keys();

    // -- M11 provenance / RunSnapshot --
    void set_run_snapshot_path(std::filesystem::path path);
    [[nodiscard]] const std::filesystem::path& run_snapshot_path() const noexcept {
        return run_snapshot_path_;
    }
    [[nodiscard]] bool run_snapshot_enabled() const noexcept { return !run_snapshot_path_.empty(); }
    [[nodiscard]] const Status& last_run_snapshot_status() const noexcept {
        return last_run_snapshot_status_;
    }
    void set_last_run_snapshot_status(Status status) noexcept;

    // -- Adapter-specific provenance facts --
    void set_node_provenance_attribute(std::string node_id, std::string key, std::string value);
    void merge_node_provenance_attributes(std::string node_id,
                                          std::map<std::string, std::string> attributes);
    [[nodiscard]] std::map<std::string, std::string> node_provenance_attributes(
        const std::string& node_id) const;
    [[nodiscard]] std::map<std::string, std::map<std::string, std::string>>
    all_node_provenance_attributes() const;
    void clear_node_provenance_attributes();

    // -------------------------------------------------------------------------
    // 运行控制
    // -------------------------------------------------------------------------

    [[nodiscard]] concurrency::CancellationToken cancellation_token() const noexcept {
        return shared_control()->cancellation_token();
    }
    // Configure before execution; activation children share the same control lifetime.
    void set_external_control(std::shared_ptr<RunControl> control) noexcept;
    [[nodiscard]] std::shared_ptr<RunControl> shared_control() const noexcept {
        return external_control_ ? external_control_ : owned_control_;
    }
    void request_cancel() noexcept;

    [[nodiscard]] concurrency::PauseToken pause_token() const noexcept {
        return shared_control()->pause_token();
    }
    void request_pause(std::string reason = {});
    void request_resume() noexcept;
    [[nodiscard]] bool pause_requested() const noexcept;
    [[nodiscard]] bool resume_requested() const noexcept {
        return shared_control()->resume_requested();
    }
    [[nodiscard]] std::string pause_reason() const;
    void mark_paused(std::string checkpoint_id = {});
    [[nodiscard]] std::string pause_checkpoint_id() const;
    [[nodiscard]] RunLifecycleState lifecycle_state() const noexcept {
        return lifecycle_state_.load(std::memory_order_acquire);
    }

    void set_resume_checkpoint(ResumeCheckpoint checkpoint);
    void clear_resume_checkpoint();
    void set_language_checkpoint(std::string node_id, std::string checkpoint_json);
    [[nodiscard]] std::map<std::string, std::string> language_checkpoints() const;
    [[nodiscard]] bool resume_checkpoint_enabled() const;
    [[nodiscard]] bool should_skip_resume_completed_node(const std::string& node_id) const;
    [[nodiscard]] std::optional<ResumeCheckpoint> resume_checkpoint() const;

    // -------------------------------------------------------------------------
    // 运行信息
    // -------------------------------------------------------------------------

    [[nodiscard]] const std::string& run_id() const noexcept { return run_id_; }
    [[nodiscard]] const std::string& workflow_name() const noexcept { return workflow_name_; }

private:
    std::string run_id_;
    std::string workflow_name_;

    // 基础设施对象
    concurrency::ThreadPool* thread_pool_ = nullptr;  // 外部注入
    memory::ObjectPool<Task> task_pool_;
    resource::ResourceManager owned_resource_manager_;
    resource::ResourceManager* external_resource_manager_ = nullptr;
    diagnostics::DiagnosticSink diagnostic_sink_;
    logging::Logger logger_;
    cache::CacheStore* cache_store_ = nullptr;

    // 事件回调
    mutable std::mutex event_mutex_;
    EventSink event_sink_;
    std::shared_ptr<trace::TraceRecorder> trace_recorder_;
    std::optional<trace::TraceSummary> trace_summary_;
    mutable Status last_trace_status_ = Status::Ok();
    std::shared_ptr<debug::DebugController> debug_controller_;

    // 取消控制
    std::shared_ptr<RunControl> owned_control_ = std::make_shared<RunControl>();
    std::shared_ptr<RunControl> external_control_;
    std::atomic<RunLifecycleState> lifecycle_state_{RunLifecycleState::kRunning};
    mutable std::mutex resume_mutex_;
    std::optional<ResumeCheckpoint> resume_checkpoint_;
    std::map<std::string, std::string> language_checkpoints_;

    mutable std::mutex data_mutex_;
    std::map<DataAddress, DataView> data_store_;
    std::shared_ptr<memory::BufferBudget> inline_budget_ =
        std::make_shared<memory::BufferBudget>(256U * 1024U * 1024U);
    std::unordered_map<std::string, std::vector<DataInputBinding>> input_bindings_;
    std::unordered_map<std::string, DataPayload> fixed_node_payloads_;

    mutable std::mutex cache_mutex_;
    std::unordered_set<std::string> cached_nodes_;
    std::unordered_map<std::string, cache::CacheKey> cache_keys_;

    std::filesystem::path run_snapshot_path_;
    Status last_run_snapshot_status_ = Status::Ok();

    mutable std::mutex provenance_mutex_;
    std::map<std::string, std::map<std::string, std::string>> node_provenance_attributes_;
};

}  // namespace runtime
}  // namespace openocean
