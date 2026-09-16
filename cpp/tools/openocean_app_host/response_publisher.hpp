#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

#include "response_encoding.hpp"
namespace openocean::app_host {
class ResponsePublisher {
public:
    using Clock = std::chrono::steady_clock;
    using Writer = std::function<void(std::string_view, Clock::time_point)>;
    ResponsePublisher(std::size_t frame_limit, std::size_t byte_limit, std::size_t count_limit,
                      std::chrono::milliseconds write_timeout, Writer writer);
    ~ResponsePublisher();
    ResponsePublisher(const ResponsePublisher&) = delete;
    ResponsePublisher& operator=(const ResponsePublisher&) = delete;
    void publish(const nlohmann::ordered_json& response, Clock::time_point deadline);
    void close() noexcept;
    bool failed() const noexcept { return failed_.load(); }

private:
    struct Pending {
        std::string line;
        Clock::time_point deadline;
    };
    void write_loop() noexcept;
    const std::size_t frame_limit_, byte_limit_, count_limit_;
    const std::chrono::milliseconds write_timeout_;
    Writer writer_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Pending> queue_;
    std::size_t reserved_bytes_ = 0, reserved_count_ = 0;
    std::atomic<bool> failed_{};
    bool closing_ = false;
    std::thread thread_;
};
}  // namespace openocean::app_host
