#include "response_publisher.hpp"

#include <algorithm>
#include <stdexcept>
namespace openocean::app_host {
ResponsePublisher::ResponsePublisher(std::size_t frame_limit, std::size_t byte_limit,
                                     std::size_t count_limit,
                                     std::chrono::milliseconds write_timeout, Writer writer)
    : frame_limit_(frame_limit),
      byte_limit_(byte_limit),
      count_limit_(count_limit),
      write_timeout_(write_timeout),
      writer_(std::move(writer)) {
    if (!frame_limit || frame_limit > byte_limit || !count_limit || write_timeout.count() <= 0)
        throw std::invalid_argument("Response queue limits must be finite and consistent");
    thread_ = std::thread([this] { write_loop(); });
}
ResponsePublisher::~ResponsePublisher() { close(); }
void ResponsePublisher::close() noexcept {
    {
        std::lock_guard lock(mutex_);
        closing_ = true;
    }
    changed_.notify_all();
    if (thread_.joinable()) thread_.join();
}
void ResponsePublisher::publish(const nlohmann::ordered_json& response,
                                Clock::time_point deadline) {
    {
        std::lock_guard lock(mutex_);
        if (failed_ || closing_ || reserved_count_ >= count_limit_ ||
            frame_limit_ > byte_limit_ - reserved_bytes_)
            throw std::runtime_error("Response queue budget exhausted or transport unavailable");
        reserved_bytes_ += frame_limit_;
        ++reserved_count_;
    }
    try {
        // Reserve before encoding. A producer cannot allocate beyond the lane's
        // aggregate budget even when all response writers are stalled.
        auto line = encode_response(response, frame_limit_ - 1);
        line.push_back('\n');
        const auto size = line.size();
        {
            std::lock_guard lock(mutex_);
            if (failed_ || closing_)
                throw std::runtime_error("Response transport closed while encoding");
            queue_.push_back({std::move(line), deadline});
            reserved_bytes_ -= frame_limit_ - size;
        }
    } catch (...) {
        std::lock_guard lock(mutex_);
        reserved_bytes_ -= frame_limit_;
        --reserved_count_;
        throw;
    }
    changed_.notify_one();
}
void ResponsePublisher::write_loop() noexcept {
    for (;;) {
        Pending pending;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return closing_ || !queue_.empty(); });
            if (queue_.empty()) return;
            pending = std::move(queue_.front());
            queue_.pop_front();
        }
        try {
            writer_(pending.line, std::min(pending.deadline, Clock::now() + write_timeout_));
        } catch (...) {
            failed_ = true;
        }
        {
            std::lock_guard lock(mutex_);
            reserved_bytes_ -= pending.line.size();
            --reserved_count_;
            if (failed_) {
                for (const auto& item : queue_) {
                    reserved_bytes_ -= item.line.size();
                    --reserved_count_;
                }
                queue_.clear();
                closing_ = true;
            }
        }
        if (failed_) return;
    }
}
}  // namespace openocean::app_host
