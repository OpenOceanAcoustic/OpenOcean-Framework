#pragma once

#include "openocean/base/status.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::resource {

inline constexpr std::uint32_t kResourceLedgerFormatVersion = 1;

struct ResourceObservation {
    std::size_t active_runs = 0;
    std::size_t queued_thread_tasks = 0;
    std::size_t active_thread_tasks = 0;
    std::size_t active_process_workers = 0;
    std::size_t idle_process_workers = 0;
    std::size_t active_worker_leases = 0;
    std::size_t shared_allocations = 0;
    std::size_t shared_bytes = 0;
    std::size_t managed_temp_directories = 0;

    [[nodiscard]] bool quiescent() const noexcept;
    [[nodiscard]] bool operator==(const ResourceObservation&) const noexcept = default;
};

struct ResourceSample {
    std::uint64_t sequence = 0;
    std::int64_t monotonic_ns = 0;
    std::string label;
    ResourceObservation observation;

    [[nodiscard]] bool operator==(const ResourceSample&) const noexcept = default;
};

struct ResourceLedgerConfig {
    std::size_t max_samples = 4096;
    std::size_t max_label_bytes = 256;
};

struct ResourceLedgerSummary {
    std::uint32_t format_version = kResourceLedgerFormatVersion;
    std::vector<ResourceSample> samples;
    ResourceSample current;
    ResourceObservation peak;
    std::uint64_t dropped_samples = 0;
};

class ResourceLedger {
public:
    explicit ResourceLedger(ResourceLedgerConfig config = {});
    ~ResourceLedger();

    ResourceLedger(const ResourceLedger&) = delete;
    ResourceLedger& operator=(const ResourceLedger&) = delete;
    ResourceLedger(ResourceLedger&&) = delete;
    ResourceLedger& operator=(ResourceLedger&&) = delete;

    [[nodiscard]] Status record(std::string label,
                                const ResourceObservation& observation) noexcept;
    [[nodiscard]] ResourceLedgerSummary summary() const;
    [[nodiscard]] Status verify_quiescent() const;
    [[nodiscard]] std::string to_json() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace openocean::resource
