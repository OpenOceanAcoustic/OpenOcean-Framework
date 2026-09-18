#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "openocean/resource/performance_policy.hpp"

namespace openocean::app_host {
// Queue admission and session ordering only. No command callback runs under mutex_.
class CommandScheduler {
public:
    using Clock = std::chrono::steady_clock;
    struct Work {
        std::string session;
        std::size_t bytes{};
        Clock::time_point deadline;
        std::function<void(bool, double)> execute;
        Clock::time_point accepted = Clock::now();
        std::function<void(std::exception_ptr)> on_failure{};
    };
    explicit CommandScheduler(const resource::PerformancePolicy& policy);
    ~CommandScheduler();
    bool submit(Work work, bool control);
    void drain();
    void stop() noexcept;
    [[nodiscard]] std::size_t failed_tasks() const noexcept { return failed_tasks_.load(); }
    [[nodiscard]] bool faulted() const noexcept { return faulted_.load(); }

private:
    void worker(std::size_t lane) noexcept;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::array<std::deque<Work>, 2> queues_;
    std::array<std::size_t, 2> bytes_{};
    std::array<std::size_t, 2> count_limit_;
    std::array<std::size_t, 2> byte_limit_;
    std::set<std::string> active_sessions_;
    std::vector<std::thread> workers_;
    std::size_t active_{};
    bool stopping_{};
    std::atomic<std::size_t> failed_tasks_{};
    std::atomic<bool> faulted_{};
};
}  // namespace openocean::app_host
