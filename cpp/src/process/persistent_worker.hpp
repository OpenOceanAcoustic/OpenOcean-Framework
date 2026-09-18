#pragma once
#include "openocean/process/process_pool.hpp"
namespace openocean::process::detail {
// Owns one persistent process and its protocol session. Pool registries never
// access platform handles, pipe state, or pending Artifact requests.
class PersistentProcessWorker {
public:
    PersistentProcessWorker(ProcessWorkerSpec spec, ProcessPoolKey key, std::string worker_id,
                            std::filesystem::path worker_dir, std::shared_ptr<void> budget_permit,
                            concurrency::CancellationToken owner_shutdown);
    ~PersistentProcessWorker();
    PersistentProcessWorker(const PersistentProcessWorker&) = delete;
    PersistentProcessWorker& operator=(const PersistentProcessWorker&) = delete;
    Status start(const concurrency::CancellationToken& cancellation = {});
    bool alive() const noexcept;
    const std::string& worker_id() const noexcept;
    std::uint64_t process_id() const noexcept;
    std::size_t request_count() const noexcept;
    std::filesystem::file_time_type last_used() const noexcept;
    ProcessRunResult run(const ProcessRunRequest& request, bool reused);
    bool reset(std::chrono::milliseconds timeout);
    bool health(std::chrono::milliseconds timeout);
    void shutdown() noexcept;
    void kill() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace openocean::process::detail
