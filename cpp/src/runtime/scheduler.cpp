/// @file scheduler.cpp
/// @brief Scheduler 的实现。

#include "openocean/runtime/scheduler.hpp"

#include <cassert>

namespace openocean {
namespace runtime {

void Scheduler::register_task(TaskId id, const std::vector<TaskId>& dependencies) {
    std::unique_lock<std::mutex> lock(mutex_);

    auto& info = tasks_[id];
    info.dependencies = dependencies;
    info.remaining.store(static_cast<int>(dependencies.size()),
                         std::memory_order_release);

    // 构建反向依赖边
    for (auto dep_id : dependencies) {
        tasks_[dep_id].dependents.push_back(id);
    }

    // 如果无依赖，直接标记为 Ready
    if (dependencies.empty()) {
        ready_list_.push_back(id);
    }
}

void Scheduler::clear() noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    tasks_.clear();
    ready_list_.clear();
    completed_count_.store(0, std::memory_order_release);
}

std::vector<TaskId> Scheduler::take_ready_tasks() {
    std::unique_lock<std::mutex> lock(mutex_);
    auto result = std::move(ready_list_);
    ready_list_.clear();
    return result;
}

void Scheduler::mark_completed(TaskId id, bool success, const ReadyCallback& on_ready) {
    std::unique_lock<std::mutex> lock(mutex_);

    auto it = tasks_.find(id);
    if (it == tasks_.end()) return;

    it->second.completed = true;
    it->second.failed = !success;
    completed_count_.fetch_add(1, std::memory_order_release);

    // 失败传播：默认策略 — 不阻断下游。
    // 完整策略见 M12 Control Flow（IfNode / ForEachNode 等处理）。

    // 遍历下游依赖，递减计数
    for (auto dep_id : it->second.dependents) {
        auto dep_it = tasks_.find(dep_id);
        if (dep_it == tasks_.end()) continue;

        int prev = dep_it->second.remaining.fetch_sub(1, std::memory_order_acq_rel);
        assert(prev > 0 && "依赖计数不应为负");
        if (prev == 1) {
            // 所有依赖已满足 → Ready
            ready_list_.push_back(dep_id);
            // 通知 DAGExecutor（可在锁外调用）
            if (on_ready) {
                // 在锁外调用回调以避免死锁
                auto cb = on_ready;
                lock.unlock();
                cb(dep_id);
                lock.lock();
            }
        }
    }
}

void Scheduler::mark_cancelled(TaskId id, const ReadyCallback& /*on_ready*/) {
    std::unique_lock<std::mutex> lock(mutex_);

    auto it = tasks_.find(id);
    if (it == tasks_.end()) return;

    it->second.completed = true;
    it->second.failed = true;
    completed_count_.fetch_add(1, std::memory_order_release);

    // 取消传播：所有下游也标记为取消
    for (auto dep_id : it->second.dependents) {
        auto dep_it = tasks_.find(dep_id);
        if (dep_it == tasks_.end() || dep_it->second.completed) continue;
        dep_it->second.completed = true;
        dep_it->second.failed = true;
        completed_count_.fetch_add(1, std::memory_order_release);

        // 递归取消（浅层：只取消直接下游）
        // 深层取消需要 DAG 遍历，在 M12 中实现
    }
}

std::size_t Scheduler::pending_count() const noexcept {
    return tasks_.size() - completed_count_.load(std::memory_order_acquire);
}

std::size_t Scheduler::ready_count() const noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    return ready_list_.size();
}

bool Scheduler::all_done() const noexcept {
    return pending_count() == 0;
}

}  // namespace runtime
}  // namespace openocean
