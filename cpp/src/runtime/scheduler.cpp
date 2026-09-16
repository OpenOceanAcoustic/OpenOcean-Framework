/// @file scheduler.cpp
/// @brief Scheduler 的实现 — 依赖计数法 + 失败传播 + 条件变量通知。

#include "openocean/runtime/scheduler.hpp"

#include <cassert>

namespace openocean {
namespace runtime {

// =============================================================================
// 图构建
// =============================================================================

void Scheduler::register_task(TaskId id, const std::vector<TaskId>& dependencies) {
    std::unique_lock<std::mutex> lock(mutex_);

    auto& info = tasks_[id];
    info.dependencies = dependencies;
    info.remaining.store(static_cast<int>(dependencies.size()), std::memory_order_release);

    // 构建反向依赖边（dep → 被谁依赖）
    for (auto dep_id : dependencies) {
        tasks_[dep_id].dependents.push_back(id);
    }

    // 如果无依赖，直接标记为 Ready
    if (dependencies.empty()) {
        ready_list_.push_back(id);
        cv_.notify_one();
    }
}

void Scheduler::clear() noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    tasks_.clear();
    ready_list_.clear();
    cancelled_list_.clear();
    completed_count_.store(0, std::memory_order_release);
}

// =============================================================================
// 调度接口
// =============================================================================

std::vector<TaskId> Scheduler::take_ready_tasks() {
    std::unique_lock<std::mutex> lock(mutex_);
    auto result = std::move(ready_list_);
    ready_list_.clear();
    return result;
}

void Scheduler::mark_completed(TaskId id, bool success) {
    std::unique_lock<std::mutex> lock(mutex_);

    auto it = tasks_.find(id);
    if (it == tasks_.end()) return;

    // 防重复完成：同一任务多次 mark_completed 只处理第一次
    if (it->second.completed) return;

    it->second.completed = true;
    it->second.failed = !success;
    completed_count_.fetch_add(1, std::memory_order_release);

    // -------------------------------------------------------------------------
    // 失败传播：上游失败 → 下游递归取消
    // 设计评审 §8 + §20.1: 上游失败不应让下游继续执行。
    // -------------------------------------------------------------------------
    if (!success) {
        for (auto dep_id : it->second.dependents) {
            cancel_downstream_locked(dep_id);
        }
        cv_.notify_one();
        return;
    }

    // -------------------------------------------------------------------------
    // 正常传播：递减下游依赖计数
    // 当 remaining 降为 0 → 所有上游已完成 → 任务就绪。
    // -------------------------------------------------------------------------
    for (auto dep_id : it->second.dependents) {
        auto dep_it = tasks_.find(dep_id);
        if (dep_it == tasks_.end()) continue;

        int prev = dep_it->second.remaining.fetch_sub(1, std::memory_order_acq_rel);
        assert(prev > 0 && "依赖计数不应为负");
        if (prev == 1) {
            // 所有依赖已满足 → Ready
            ready_list_.push_back(dep_id);
        }
    }

    cv_.notify_one();
}

// =============================================================================
// 取消传播
// =============================================================================

void Scheduler::mark_cancelled(TaskId id) {
    std::unique_lock<std::mutex> lock(mutex_);
    cancel_downstream_locked(id);
}

void Scheduler::cancel_downstream_locked(TaskId id) {
    std::vector<TaskId> pending{id};
    while (!pending.empty()) {
        const auto current = pending.back();
        pending.pop_back();
        auto it = tasks_.find(current);
        if (it == tasks_.end() || it->second.completed) continue;
        it->second.completed = true;
        it->second.failed = true;
        completed_count_.fetch_add(1, std::memory_order_release);
        cancelled_list_.push_back(current);
        pending.insert(pending.end(), it->second.dependents.rbegin(), it->second.dependents.rend());
    }
}

std::vector<TaskId> Scheduler::take_cancelled_tasks() {
    std::unique_lock<std::mutex> lock(mutex_);
    auto result = std::move(cancelled_list_);
    cancelled_list_.clear();
    return result;
}

// =============================================================================
// 查询
// =============================================================================

std::size_t Scheduler::pending_count() const noexcept {
    return tasks_.size() - completed_count_.load(std::memory_order_acquire);
}

std::size_t Scheduler::ready_count() const noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    return ready_list_.size();
}

bool Scheduler::all_done() const noexcept { return pending_count() == 0; }

bool Scheduler::is_stranded(std::size_t active_workers) const noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    return active_workers == 0 &&
           completed_count_.load(std::memory_order_acquire) < tasks_.size() &&
           ready_list_.empty() && cancelled_list_.empty();
}

bool Scheduler::wait_for_work(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                        [this] { return !ready_list_.empty() || !cancelled_list_.empty(); });
}

}  // namespace runtime
}  // namespace openocean
