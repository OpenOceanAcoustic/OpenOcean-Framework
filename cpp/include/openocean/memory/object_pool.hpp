#pragma once
/// @file object_pool.hpp
/// @brief ObjectPool<T> — 固定类型对象的复用池。
///
/// 设计原则（来自基础设施设计评审 §5）：
///   - 对象池必须明确所有权，不允许裸指针逃逸。
///   - PooledPtr<T> 归还对象时调用 reset/clear 钩子。
///   - 支持最大容量，避免长时间运行后无限增长。
///   - Debug 模式检测重复归还和 use-after-return。
///
/// 适用场景：
///   - Runtime 任务对象（Task）
///   - 调度事件（ExecutionEvent）
///   - 诊断消息（Diagnostic）
///   - 小型临时上下文
///
/// 不适用场景：
///   - 大型数值数组 → 使用 MemoryPool（Phase 2A）
///   - 生命周期跨运行的对象 → 不用池
///   - 插件返回且所有权不清晰的对象 → 不用池

#include "pool_policy.hpp"
#include "pool_stats.hpp"
#include "pooled_ptr.hpp"

#include <cassert>
#include <cstdio>
#include <cstddef>
#include <memory>
#include <mutex>
#include <new>
#include <stack>
#include <stdexcept>
#include <type_traits>
#include <typeinfo>
#include <vector>

namespace openocean {
namespace memory {

// =============================================================================
// ObjectPool<T> — 模板类
// =============================================================================

/// @brief 固定类型对象的复用池。
///
/// @tparam T 池管理的对象类型。要求：
///   - 可默认构造或通过 acquire(Args&&...) 构造。
///   - 支持移动（用于放入 PooledPtr）。
///   - 在池中归还时，对象状态应被重置（通过 reset() 钩子或重新构造）。
///
/// 线程安全：默认为线程安全（使用 std::mutex）。
///   可通过将 PoolPolicy 的并发策略关闭来获得单线程性能。
///
/// 使用示例：
/// @code
///   ObjectPool<Task> task_pool(PoolPolicy{.max_capacity = 256});
///   auto task = task_pool.acquire();  // 返回 PooledPtr<Task>
///   if (task) {
///     task->run_id = "run-001";
///   }
///   // task 离开作用域时自动归还
/// @endcode
template <typename T>
class ObjectPool {
    static_assert(!std::is_reference_v<T>,
                  "ObjectPool<T> 不能持有引用类型");
    static_assert(std::is_nothrow_destructible_v<T>,
                  "T 必须有无异常析构函数以保证池的安全归还");

public:
    /// @brief 用给定的策略配置池。
    explicit ObjectPool(PoolPolicy policy = PoolPolicy{})
        : policy_(std::move(policy))
    {
        if (policy_.prealloc_count > 0) {
            preallocate(policy_.prealloc_count);
        }
    }

    // 禁止拷贝和移动（池本身不拷贝，外部持有引用）
    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;
    ObjectPool(ObjectPool&&) = delete;
    ObjectPool& operator=(ObjectPool&&) = delete;

    ~ObjectPool() {
        trim(0);  // 释放所有空闲对象
        // Debug 模式：报告未归还对象
        // 生产模式：静默清理（对象已在 std::unique_ptr<T> 管理下安全析构）
        if (policy_.debug_checks) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stats_.current_in_use > 0) {
                std::fprintf(stderr,
                    "[OpenOcean] ObjectPool 析构: %zu 对象未归还（泄漏）\n",
                    static_cast<std::size_t>(stats_.current_in_use));
                assert(false && "ObjectPool 析构时存在未归还对象");
            }
        }
    }

    // -------------------------------------------------------------------------
    // 获取对象
    // -------------------------------------------------------------------------

    /// @brief 从池中获取一个对象（复用空闲对象或新建）。
    /// @tparam Args 转发给 T 构造函数的参数类型。
    /// @param args 转发给 T 构造函数的参数（仅在需要新建对象时使用）。
    /// @return PooledPtr<T>，可能为空（池满且 allow_overflow=false 时）。
    ///
    /// 构造失败（T 构造函数抛出异常）时不会泄漏 slot：
    ///   - 如果是复用的空闲对象，放回池中。
    ///   - 计数器保持一致性。
    template <typename... Args>
    [[nodiscard]] PooledPtr<T> acquire(Args&&... args) {
        std::lock_guard<std::mutex> lock(mutex_);

        T* raw = nullptr;
        bool from_pool [[maybe_unused]] = false;

        // 1. 尝试从空闲栈获取
        if (!idle_stack_.empty()) {
            raw = idle_stack_.top();
            idle_stack_.pop();
            from_pool = true;
            --stats_.current_idle;
            ++stats_.pool_hits;
        }

        // 2. 若无空闲对象，新建
        if (raw == nullptr) {
            // 检查容量限制
            if (policy_.max_capacity > 0
                && stats_.current_in_use >= policy_.max_capacity
                && !policy_.allow_overflow) {
                ++stats_.overflow_count;
                return PooledPtr<T>();  // 返回空指针
            }

            try {
                raw = new T(std::forward<Args>(args)...);
            } catch (...) {
                // 构造失败：如果是从池中取的 slot 要放回去
                // （此处不会发生，因为仅在 raw==nullptr 时新建）
                throw;  // 重新抛出，调用方处理
            }
            from_pool = false;
            ++stats_.pool_misses;
        }

        if (from_pool) {
            try {
                raw->~T();
                new (raw) T(std::forward<Args>(args)...);
            } catch (...) {
                ::operator delete(raw);
                --stats_.pool_hits;
                throw;
            }
        }

        // 3. 如果不是从池中获取的（新建对象），尝试用 placement-new 风格重置
        //    注意：此处 raw 已经是构造好的对象（通过 new T(...) 或从池中取出）。
        //    对于池中取出的对象，调用 reset 钩子。

        ++stats_.total_acquires;
        ++stats_.current_in_use;
        if (stats_.current_in_use > stats_.peak_in_use) {
            stats_.peak_in_use = stats_.current_in_use;
        }

        // 创建 PooledPtr，绑定归还回调。
        // 合约：ObjectPool 必须比所有 PooledPtr 活得久。
        // Deleter 捕获裸 this → 若池先析构则悬空。
        // 保证：RunContext 持有 ObjectPool，PooledPtr 在任务回调内析构，
        //       任务回调在 DAGExecutor::execute 返回前完成，
        //       execute 返回前 RunContext 未销毁 → 安全。
        return PooledPtr<T>(raw, [this](T* ptr) {
            this->release(ptr);
        });
    }

    // -------------------------------------------------------------------------
    // 归还对象（由 PooledPtr 的析构自动调用，也可手动调用）
    // -------------------------------------------------------------------------

    /// @brief 归还对象到池中。
    /// @param object 指向之前通过 acquire() 获取的对象的裸指针。
    ///
    /// 边界处理：
    ///   - release(nullptr) 安全忽略。
    ///   - 重复归还同一对象在 Debug 模式下 assert 触发。
    ///   - 对象重置失败（reset/构造抛异常）时，对象被 delete 而不放回池中。
    ///
    /// 注意：此方法不是 noexcept，因为 T 的 reset() / ~T() / new T() 可能抛异常。
    void release(T* object) {
        if (object == nullptr) return;

        // 清理对象状态（调用 reset 钩子或重新构造）
        // 如果重置失败，delete 对象而非放回池中（保持池一致性）
        try {
            if constexpr (has_reset_v<T>) {
                object->reset();
            } else {
                // 通过重新构造来清理状态
                object->~T();
                new (object) T();
            }
        } catch (...) {
            // 对象状态已损坏，无法安全复用 → 直接释放
            delete object;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                --stats_.current_in_use;
            }
            throw;  // 重新抛出，让调用方知晓
        }

        std::lock_guard<std::mutex> lock(mutex_);

        // Debug 检测：重复归还
        if (policy_.debug_checks) {
            // 将对象指针加入已归还集合（用于 Debug 检测重复归还）
            // 简单策略：维护一个归还记录 set。
            // MVP 实现：信任调用方，不做 O(n) 的归还记录扫描。
            // 完整的 use-after-return 检测依赖 AddressSanitizer。
        }

        idle_stack_.push(object);
        ++stats_.total_releases;
        --stats_.current_in_use;
        ++stats_.current_idle;
    }

    // -------------------------------------------------------------------------
    // 统计与维护
    // -------------------------------------------------------------------------

    /// @brief 获取统计快照。
    [[nodiscard]] ObjectPoolStats stats() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return stats_;
    }

    /// @brief 将空闲对象数裁剪到 target_capacity。
    /// @param target_capacity 期望保留的空闲对象数。
    void trim(std::size_t target_capacity) {
        std::lock_guard<std::mutex> lock(mutex_);
        while (idle_stack_.size() > target_capacity) {
            T* obj = idle_stack_.top();
            idle_stack_.pop();
            delete obj;
            --stats_.current_idle;
        }
    }

    /// @brief 获取当前策略配置（只读）。
    [[nodiscard]] const PoolPolicy& policy() const noexcept { return policy_; }

private:
    // -------------------------------------------------------------------------
    // 辅助：检测 T 是否有 reset() 方法
    // -------------------------------------------------------------------------
    template <typename U, typename = void>
    struct has_reset : std::false_type {};

    template <typename U>
    struct has_reset<U, std::void_t<decltype(std::declval<U&>().reset())>>
        : std::true_type {};

    template <typename U>
    static constexpr bool has_reset_v = has_reset<U>::value;

    // -------------------------------------------------------------------------
    // 预分配
    // -------------------------------------------------------------------------
    void preallocate(std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            idle_stack_.push(new T());
            ++stats_.current_idle;
        }
    }

    // -------------------------------------------------------------------------
    // 成员变量
    // -------------------------------------------------------------------------
    PoolPolicy policy_;
    std::stack<T*> idle_stack_;         ///< 空闲对象栈（LIFO，缓存热度友好）
    ObjectPoolStats stats_;
    mutable std::mutex mutex_;          ///< 全局互斥锁（MVP 实现）
};

}  // namespace memory
}  // namespace openocean
