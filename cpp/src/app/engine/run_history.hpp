#pragma once
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

#include "openocean/debug/debug_controller.hpp"
#include "run_types.hpp"
namespace openocean::app::engine {
struct RunEventSegment {
    std::filesystem::path path;
    std::uint64_t first_sequence = 0;
    std::uint64_t last_sequence = 0;
    std::size_t count = 0;
    std::string payload_digest;
};
class RunEventJournal {
public:
    RunEventJournal(std::filesystem::path root, std::string run_id,
                    std::size_t max_pending_records = 4096,
                    std::size_t max_pending_bytes = 64U * 1024U * 1024U);
    ~RunEventJournal();
    RunEventJournal(const RunEventJournal&) = delete;
    RunEventJournal& operator=(const RunEventJournal&) = delete;
    Status append(const EngineEvent& event);
    Status finish();
    Status recover(std::uint64_t expected_next_sequence);
    std::vector<std::filesystem::path> segments() const;
    std::vector<RunEventSegment> segment_records() const;

private:
    struct PendingRecord {
        std::uint64_t sequence = 0;
        std::string line;
    };
    void writer_loop() noexcept;
    Status write_segment(const std::vector<PendingRecord>& records);
    void stop_and_join() noexcept;
    std::filesystem::path root_;
    mutable std::mutex mutex_;
    std::condition_variable work_available_;
    std::condition_variable capacity_available_;
    std::deque<PendingRecord> pending_;
    std::vector<RunEventSegment> segment_records_;
    std::size_t pending_bytes_ = 0;
    std::size_t max_pending_records_ = 0;
    std::size_t max_pending_bytes_ = 0;
    std::uint64_t received_sequence_ = 0;
    bool accepting_ = true;
    bool stop_requested_ = false;
    bool incomplete_ = false;
    Status failure_ = Status::Ok();
    std::thread writer_;
};
struct RunDebugHistory {
    debug::DebugSessionStatus status;
    std::vector<debug::DebugCallFrame> frames;
    std::vector<debug::DebugWatchValue> watches;
};
class RunHistory {
public:
    explicit RunHistory(std::filesystem::path root) : root_(std::move(root)) {}
    Status publish_debug(const RunDebugHistory& value) const;
    Result<RunDebugHistory> debug(const std::string& id) const;
    Result<bool> contains(const std::string& run_id) const;
    Status publish(const EngineRunStatus& status, const EngineEvents& events,
                   const std::vector<RunEventSegment>& segments) const;
    Result<EngineRunStatus> status(const std::string& run_id) const;
    Result<EngineEvents> events(const std::string& run_id, std::uint64_t after,
                                std::size_t limit = 500) const;

private:
    std::filesystem::path path(const std::string& run_id) const;
    std::filesystem::path root_;
};
}  // namespace openocean::app::engine
