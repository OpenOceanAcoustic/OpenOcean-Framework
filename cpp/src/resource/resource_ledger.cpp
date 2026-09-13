#include "openocean/resource/resource_ledger.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>
#include <sstream>
#include <utility>

#include <iterator>

namespace openocean::resource {
namespace {

bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

void update_peak(ResourceObservation& peak, const ResourceObservation& value) noexcept {
    peak.active_runs = std::max(peak.active_runs, value.active_runs);
    peak.queued_thread_tasks = std::max(peak.queued_thread_tasks, value.queued_thread_tasks);
    peak.active_thread_tasks = std::max(peak.active_thread_tasks, value.active_thread_tasks);
    peak.active_process_workers =
        std::max(peak.active_process_workers, value.active_process_workers);
    peak.idle_process_workers =
        std::max(peak.idle_process_workers, value.idle_process_workers);
    peak.active_worker_leases =
        std::max(peak.active_worker_leases, value.active_worker_leases);
    peak.shared_allocations = std::max(peak.shared_allocations, value.shared_allocations);
    peak.shared_bytes = std::max(peak.shared_bytes, value.shared_bytes);
    peak.managed_temp_directories =
        std::max(peak.managed_temp_directories, value.managed_temp_directories);
}

nlohmann::json observation_json(const ResourceObservation& value) {
    return {
        {"active_process_workers", value.active_process_workers},
        {"active_runs", value.active_runs},
        {"active_thread_tasks", value.active_thread_tasks},
        {"active_worker_leases", value.active_worker_leases},
        {"idle_process_workers", value.idle_process_workers},
        {"managed_temp_directories", value.managed_temp_directories},
        {"queued_thread_tasks", value.queued_thread_tasks},
        {"shared_allocations", value.shared_allocations},
        {"shared_bytes", value.shared_bytes},
    };
}

nlohmann::json sample_json(const ResourceSample& value) {
    auto json = observation_json(value.observation);
    json["label"] = value.label;
    json["monotonic_ns"] = value.monotonic_ns;
    json["sequence"] = value.sequence;
    return json;
}

void append_nonzero(std::ostringstream& message,
                    std::string_view name,
                    std::size_t value,
                    bool& first) {
    if (value == 0) return;
    if (!first) message << ", ";
    first = false;
    message << name << '=' << value;
}

}  // namespace

struct ResourceLedger::Impl {
    explicit Impl(ResourceLedgerConfig value) : config(std::move(value)) {}

    ResourceLedgerConfig config;
    mutable std::mutex mutex;
    std::deque<ResourceSample> samples;
    ResourceSample current;
    ResourceObservation peak;
    std::uint64_t next_sequence = 1;
    std::uint64_t dropped_samples = 0;
};

bool ResourceObservation::quiescent() const noexcept {
    return active_runs == 0 &&
           queued_thread_tasks == 0 &&
           active_thread_tasks == 0 &&
           active_process_workers == 0 &&
           idle_process_workers == 0 &&
           active_worker_leases == 0 &&
           shared_allocations == 0 &&
           shared_bytes == 0 &&
           managed_temp_directories == 0;
}

ResourceLedger::ResourceLedger(ResourceLedgerConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

ResourceLedger::~ResourceLedger() = default;

Status ResourceLedger::record(std::string label,
                              const ResourceObservation& observation) noexcept {
    try {
        if (!impl_) {
            return Status::Error(ErrorCode::kInternal, "Resource ledger is unavailable");
        }
        if (label.empty() || contains_nul(label) ||
            label.size() > impl_->config.max_label_bytes) {
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "Resource sample label is invalid");
        }
        if (impl_->config.max_samples == 0) {
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "Resource ledger max_samples must be positive");
        }

        ResourceSample sample;
        sample.label = std::move(label);
        sample.observation = observation;
        sample.monotonic_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

        std::lock_guard lock(impl_->mutex);
        sample.sequence = impl_->next_sequence++;
        update_peak(impl_->peak, observation);
        impl_->current = sample;
        if (impl_->samples.size() == impl_->config.max_samples) {
            impl_->samples.pop_front();
            ++impl_->dropped_samples;
        }
        impl_->samples.push_back(std::move(sample));
        return Status::Ok();
    } catch (const std::exception&) {
        return Status::Error(ErrorCode::kResourceExhausted,
                             "Unable to record resource sample");
    }
}

ResourceLedgerSummary ResourceLedger::summary() const {
    std::lock_guard lock(impl_->mutex);
    ResourceLedgerSummary result;
    result.samples.reserve(impl_->samples.size());
    for (const auto& sample : impl_->samples) {
        result.samples.push_back(sample);
    }
    result.current = impl_->current;
    result.peak = impl_->peak;
    result.dropped_samples = impl_->dropped_samples;
    return result;
}

Status ResourceLedger::verify_quiescent() const {
    const auto value = summary().current.observation;
    if (value.quiescent()) return Status::Ok();

    std::ostringstream message;
    message << "Resource ledger is not quiescent: ";
    bool first = true;
    append_nonzero(message, "active_runs", value.active_runs, first);
    append_nonzero(message, "queued_thread_tasks", value.queued_thread_tasks, first);
    append_nonzero(message, "active_thread_tasks", value.active_thread_tasks, first);
    append_nonzero(message, "active_process_workers", value.active_process_workers, first);
    append_nonzero(message, "idle_process_workers", value.idle_process_workers, first);
    append_nonzero(message, "active_worker_leases", value.active_worker_leases, first);
    append_nonzero(message, "shared_allocations", value.shared_allocations, first);
    append_nonzero(message, "shared_bytes", value.shared_bytes, first);
    append_nonzero(message,
                   "managed_temp_directories",
                   value.managed_temp_directories,
                   first);
    return Status::Error(ErrorCode::kResourceExhausted, message.str());
}

std::string ResourceLedger::to_json() const {
    const auto value = summary();
    nlohmann::json samples = nlohmann::json::array();
    std::transform(value.samples.begin(), value.samples.end(), std::back_inserter(samples), sample_json);
    return nlohmann::json{
        {"current", observation_json(value.current.observation)},
        {"dropped_samples", value.dropped_samples},
        {"format", "openocean.resource_ledger"},
        {"format_version", value.format_version},
        {"peak", observation_json(value.peak)},
        {"samples", std::move(samples)},
    }.dump();
}

}  // namespace openocean::resource
