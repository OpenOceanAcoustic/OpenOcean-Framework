#include "command_scheduler.hpp"

#include <algorithm>
namespace openocean::app_host {
CommandScheduler::CommandScheduler(const resource::PerformancePolicy& policy)
    : count_limit_{static_cast<std::size_t>(policy.command_queue_count),
                   static_cast<std::size_t>(policy.control_queue_count)},
      byte_limit_{static_cast<std::size_t>(policy.command_queue_bytes),
                  static_cast<std::size_t>(policy.control_queue_bytes)} {
    try {
        for (int i = 0; i < 4; ++i) workers_.emplace_back([this] { worker(0); });
        for (int i = 0; i < 2; ++i) workers_.emplace_back([this] { worker(1); });
    } catch (...) {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        condition_.notify_all();
        for (auto& thread : workers_) thread.join();
        throw;
    }
}
CommandScheduler::~CommandScheduler() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    condition_.notify_all();
    for (auto& thread : workers_) thread.join();
}
bool CommandScheduler::submit(Work work, bool control) {
    const std::size_t lane = control ? 1 : 0;
    std::lock_guard lock(mutex_);
    if (stopping_ || faulted_ || queues_[lane].size() >= count_limit_[lane] ||
        work.bytes > byte_limit_[lane] - bytes_[lane])
        return false;
    const auto bytes = work.bytes;
    queues_[lane].push_back(std::move(work));
    bytes_[lane] += bytes;
    condition_.notify_all();
    return true;
}
void CommandScheduler::stop() noexcept {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        queues_[0].clear();
        queues_[1].clear();
        bytes_ = {};
    }
    condition_.notify_all();
}
void CommandScheduler::drain() {
    std::unique_lock lock(mutex_);
    condition_.wait(lock,
                    [this] { return queues_[0].empty() && queues_[1].empty() && active_ == 0; });
}
void CommandScheduler::worker(std::size_t lane) noexcept try {
    while (true) {
        Work work;
        {
            std::unique_lock lock(mutex_);
            auto ready = [&] {
                return std::find_if(queues_[lane].begin(), queues_[lane].end(),
                                    [&](const Work& item) {
                                        return lane == 1 || item.session.empty() ||
                                               !active_sessions_.contains(item.session);
                                    });
            };
            condition_.wait(lock, [&] { return stopping_ || ready() != queues_[lane].end(); });
            auto it = ready();
            if (it == queues_[lane].end()) {
                if (stopping_)
                    return;
                else
                    continue;
            }
            // Allocate session registration before taking queue ownership.
            if (lane == 0 && !it->session.empty()) active_sessions_.insert(it->session);
            work = std::move(*it);
            queues_[lane].erase(it);
            bytes_[lane] -= work.bytes;
            ++active_;
        }
        struct Completion {
            CommandScheduler& owner;
            const std::string& session;
            std::size_t lane;
            ~Completion() {
                {
                    std::lock_guard lock(owner.mutex_);
                    --owner.active_;
                    if (lane == 0) owner.active_sessions_.erase(session);
                }
                owner.condition_.notify_all();
            }
        } completion{*this, work.session, lane};
        auto now = Clock::now();
        try {
            work.execute(now >= work.deadline,
                         std::chrono::duration<double, std::milli>(now - work.accepted).count());
        } catch (...) {
            ++failed_tasks_;
            if (work.on_failure) {
                try {
                    work.on_failure(std::current_exception());
                } catch (...) {
                    faulted_ = true;
                    std::lock_guard lock(mutex_);
                    stopping_ = true;
                    queues_[0].clear();
                    queues_[1].clear();
                    bytes_ = {};
                }
            }
        }
    }
} catch (...) {
    // Infrastructure failure is observable and closes admission. Accepted work
    // whose result cannot be published remains unknown; never replay it here.
    faulted_ = true;
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        queues_[0].clear();
        queues_[1].clear();
        bytes_ = {};
    }
    condition_.notify_all();
}
}  // namespace openocean::app_host
