#pragma once
/// @file scheduler.hpp
/// @brief Standalone deterministic simulation event scheduler.

#include "openocean/simulation/contracts.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <string>
#include <unordered_set>
#include <vector>

namespace openocean::simulation {

struct SimulationEvent {
    std::string event_id;
    std::string target_node_id;
    std::string target_pin_id;
    SimTime time = SimTime::from_nanoseconds(0).value();
    std::int32_t priority = 0;
    std::uint64_t sequence = 0;
    std::vector<std::uint8_t> payload;
    std::string payload_digest;
    bool external = false;
};

enum class SimulationRunState : std::uint8_t {
    kCompleted = 0,
    kPaused,
    kCancelled,
    kFailed,
};

struct SimulationRunSummary {
    SimulationRunState state = SimulationRunState::kCompleted;
    std::uint64_t processed_events = 0;
    std::uint64_t emitted_events = 0;
    std::optional<std::int64_t> final_time_ns;
    std::uint64_t pending_events = 0;
};

using SimulationEventHandler = std::function<
    Result<std::vector<SimulationEvent>>(const SimulationEvent&)>;
using SimulationBoundaryCheck = std::function<bool()>;

class DeterministicScheduler {
public:
    explicit DeterministicScheduler(SimulationLimits limits) noexcept;

    [[nodiscard]] Status enqueue(SimulationEvent& event) noexcept;
    [[nodiscard]] Status enqueue(SimulationEvent&& event) noexcept;
    [[nodiscard]] Result<SimulationEvent> pop_next() noexcept;

    [[nodiscard]] Result<SimulationRunSummary> run(
        const SimulationEventHandler& handler,
        const SimulationBoundaryCheck& pause_requested = {},
        const SimulationBoundaryCheck& cancel_requested = {}) noexcept;

    [[nodiscard]] std::uint64_t pending_events() const noexcept;
    [[nodiscard]] std::vector<SimulationEvent> snapshot_pending_events() const;
    [[nodiscard]] std::uint64_t next_sequence() const noexcept { return next_sequence_; }
    [[nodiscard]] Status restore(std::vector<SimulationEvent> pending_events,
                                 std::uint64_t next_sequence,
                                 std::optional<std::int64_t> current_time_ns);
    [[nodiscard]] std::optional<std::int64_t> current_time_ns() const noexcept {
        return current_time_ns_;
    }

private:
    struct LaterEvent {
        [[nodiscard]] bool operator()(const SimulationEvent& lhs,
                                      const SimulationEvent& rhs) const noexcept;
    };

    [[nodiscard]] Status enqueue_impl(SimulationEvent& event) noexcept;
    [[nodiscard]] Status enqueue_batch(std::vector<SimulationEvent>& events) noexcept;

    SimulationLimits limits_;
    std::priority_queue<SimulationEvent, std::vector<SimulationEvent>, LaterEvent> queue_;
    std::unordered_set<std::uint64_t> sequences_;
    std::uint64_t next_sequence_ = 1;
    bool sequence_exhausted_ = false;
    std::optional<std::int64_t> current_time_ns_;
};

[[nodiscard]] Result<std::vector<SimulationEvent>> schedule_clock_domain(
    const TimeDomainSpec& domain, const SimulationLimits& limits) noexcept;

}  // namespace openocean::simulation
