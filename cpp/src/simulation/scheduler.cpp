#include "openocean/simulation/scheduler.hpp"

#include <limits>
#include <string_view>
#include <tuple>
#include <utility>

namespace openocean::simulation {
namespace {

Status scheduler_error(ErrorCode code, std::string message) noexcept {
    return Status::Error(code, std::move(message), "simulation.scheduler");
}

template <typename T>
Result<T> scheduler_result_error(ErrorCode code, std::string message) noexcept {
    return Result<T>::Error(scheduler_error(code, std::move(message)));
}

bool valid_event_id(std::string_view value) noexcept {
    return !value.empty() && value.size() <= 128U && value.find('\0') == std::string_view::npos;
}

}  // namespace

DeterministicScheduler::DeterministicScheduler(SimulationLimits limits) noexcept
    : limits_(std::move(limits)) {}

bool DeterministicScheduler::LaterEvent::operator()(const SimulationEvent& lhs,
                                                    const SimulationEvent& rhs) const noexcept {
    return std::tuple{lhs.time.nanoseconds(), lhs.priority, lhs.sequence} >
           std::tuple{rhs.time.nanoseconds(), rhs.priority, rhs.sequence};
}

Status DeterministicScheduler::enqueue(SimulationEvent& event) noexcept {
    return enqueue_impl(event);
}

Status DeterministicScheduler::enqueue(SimulationEvent&& event) noexcept {
    return enqueue_impl(event);
}

Status DeterministicScheduler::enqueue_impl(SimulationEvent& event) noexcept {
    try {
        auto limits_status = limits_.validate();
        if (!limits_status.ok()) return limits_status;
        if (!valid_event_id(event.event_id) || !valid_event_id(event.target_node_id) ||
            !valid_event_id(event.target_pin_id)) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "simulation event identifiers are invalid");
        }
        if (!event.payload.empty() && event.payload_digest.empty()) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "nonempty event payload requires a digest");
        }
        const auto time_ns = event.time.nanoseconds();
        if (time_ns < 0) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "simulation event time must not be negative");
        }
        if (current_time_ns_.has_value() && time_ns < *current_time_ns_) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "cannot enqueue an event earlier than scheduler time");
        }
        if (limits_.end_time_ns.has_value() && time_ns > *limits_.end_time_ns) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "simulation event exceeds end_time_ns");
        }
        if (queue_.size() >= limits_.max_pending_events) {
            return scheduler_error(ErrorCode::kResourceExhausted,
                                   "maximum pending event count exhausted");
        }

        std::uint64_t sequence = event.sequence;
        if (sequence == 0) {
            if (sequence_exhausted_) {
                return scheduler_error(ErrorCode::kResourceExhausted,
                                       "simulation event sequence exhausted");
            }
            sequence = next_sequence_;
        }
        if (sequences_.contains(sequence)) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "duplicate simulation event sequence");
        }

        sequences_.insert(sequence);
        event.sequence = sequence;
        if (sequence == std::numeric_limits<std::uint64_t>::max()) {
            sequence_exhausted_ = true;
        } else if (sequence >= next_sequence_) {
            next_sequence_ = sequence + 1;
        }
        try {
            queue_.push(event);
        } catch (...) {
            sequences_.erase(sequence);
            return scheduler_error(ErrorCode::kResourceExhausted,
                                   "unable to store simulation event");
        }
        return Status::Ok();
    } catch (...) {
        return scheduler_error(ErrorCode::kInternal, "unexpected scheduler enqueue failure");
    }
}

Status DeterministicScheduler::enqueue_batch(std::vector<SimulationEvent>& events) noexcept {
    try {
        DeterministicScheduler staged = *this;
        auto staged_events = events;
        for (auto& event : staged_events) {
            const auto status = staged.enqueue(event);
            if (!status.ok()) return status;
        }

        queue_.swap(staged.queue_);
        sequences_.swap(staged.sequences_);
        next_sequence_ = staged.next_sequence_;
        sequence_exhausted_ = staged.sequence_exhausted_;
        for (std::size_t index = 0; index < events.size(); ++index) {
            events[index].sequence = staged_events[index].sequence;
        }
        return Status::Ok();
    } catch (...) {
        return scheduler_error(ErrorCode::kResourceExhausted,
                               "unable to stage emitted event batch");
    }
}

Result<SimulationEvent> DeterministicScheduler::pop_next() noexcept {
    try {
        if (queue_.empty()) {
            return scheduler_result_error<SimulationEvent>(ErrorCode::kInvalidArgument,
                                                           "simulation event queue is empty");
        }
        SimulationEvent event = queue_.top();
        queue_.pop();
        current_time_ns_ = event.time.nanoseconds();
        return Result<SimulationEvent>::Ok(std::move(event));
    } catch (...) {
        return scheduler_result_error<SimulationEvent>(ErrorCode::kInternal,
                                                       "unexpected scheduler pop failure");
    }
}

Result<SimulationRunSummary> DeterministicScheduler::run(
    const SimulationEventHandler& handler, const SimulationBoundaryCheck& pause_requested,
    const SimulationBoundaryCheck& cancel_requested) noexcept {
    try {
        if (!handler) {
            return scheduler_result_error<SimulationRunSummary>(
                ErrorCode::kInvalidArgument, "simulation event handler is empty");
        }
        SimulationRunSummary summary;
        std::optional<std::int64_t> zero_advance_time;
        std::uint64_t zero_advance_count = 0;

        while (!queue_.empty()) {
            if (cancel_requested && cancel_requested()) {
                summary.state = SimulationRunState::kCancelled;
                break;
            }
            if (pause_requested && pause_requested()) {
                summary.state = SimulationRunState::kPaused;
                break;
            }
            if (summary.processed_events >= limits_.max_events) {
                return scheduler_result_error<SimulationRunSummary>(
                    ErrorCode::kResourceExhausted, "maximum event budget exhausted");
            }

            const auto next_time = queue_.top().time.nanoseconds();
            if (zero_advance_time == next_time) {
                ++zero_advance_count;
            } else {
                zero_advance_time = next_time;
                zero_advance_count = 1;
            }
            if (zero_advance_count > limits_.max_zero_advance_events) {
                return scheduler_result_error<SimulationRunSummary>(
                    ErrorCode::kResourceExhausted, "maximum zero-advance event budget exhausted");
            }

            auto popped = pop_next();
            if (popped.is_error()) {
                return Result<SimulationRunSummary>::Error(popped.status());
            }
            auto emitted = handler(popped.value());
            if (emitted.is_error()) {
                return Result<SimulationRunSummary>::Error(emitted.status());
            }
            ++summary.processed_events;
            summary.final_time_ns = current_time_ns_;
            const auto status = enqueue_batch(emitted.value());
            if (!status.ok()) {
                return Result<SimulationRunSummary>::Error(status);
            }
            summary.emitted_events += static_cast<std::uint64_t>(emitted.value().size());
        }
        summary.pending_events = pending_events();
        return Result<SimulationRunSummary>::Ok(std::move(summary));
    } catch (...) {
        return scheduler_result_error<SimulationRunSummary>(ErrorCode::kInternal,
                                                            "unexpected scheduler run failure");
    }
}

std::uint64_t DeterministicScheduler::pending_events() const noexcept {
    return static_cast<std::uint64_t>(queue_.size());
}

std::vector<SimulationEvent> DeterministicScheduler::snapshot_pending_events() const {
    auto copy = queue_;
    std::vector<SimulationEvent> events;
    events.reserve(copy.size());
    while (!copy.empty()) {
        events.push_back(copy.top());
        copy.pop();
    }
    return events;
}

Status DeterministicScheduler::restore(std::vector<SimulationEvent> pending_events,
                                       std::uint64_t next_sequence,
                                       std::optional<std::int64_t> current_time_ns) {
    if (next_sequence == 0 || (current_time_ns.has_value() && *current_time_ns < 0)) {
        return scheduler_error(ErrorCode::kInvalidArgument, "restored scheduler cursor is invalid");
    }
    DeterministicScheduler candidate(limits_);
    candidate.next_sequence_ = next_sequence;
    candidate.current_time_ns_ = current_time_ns;
    for (auto& event : pending_events) {
        if (event.sequence == 0 || event.sequence >= next_sequence ||
            (current_time_ns.has_value() && event.time.nanoseconds() < *current_time_ns)) {
            return scheduler_error(ErrorCode::kInvalidArgument, "restored event cursor is invalid");
        }
        const auto [_, inserted] = candidate.sequences_.insert(event.sequence);
        if (!inserted || candidate.queue_.size() >= limits_.max_pending_events) {
            return scheduler_error(ErrorCode::kInvalidArgument,
                                   "restored event sequence is duplicated or over budget");
        }
        candidate.queue_.push(std::move(event));
    }
    *this = std::move(candidate);
    return Status::Ok();
}

Result<std::vector<SimulationEvent>> schedule_clock_domain(
    const TimeDomainSpec& domain, const SimulationLimits& limits) noexcept {
    try {
        const auto domain_status = domain.validate();
        if (!domain_status.ok()) {
            return Result<std::vector<SimulationEvent>>::Error(domain_status);
        }
        auto limits_status = limits.validate();
        if (!limits_status.ok()) {
            return Result<std::vector<SimulationEvent>>::Error(limits_status);
        }
        if (domain.mode != TimeDomainMode::kFixedStep) {
            return scheduler_result_error<std::vector<SimulationEvent>>(
                ErrorCode::kInvalidArgument, "clock domain must use fixed-step mode");
        }
        if (!limits.end_time_ns.has_value() && !limits.max_steps.has_value()) {
            return scheduler_result_error<std::vector<SimulationEvent>>(
                ErrorCode::kInvalidArgument, "fixed-step clock requires end_time_ns or max_steps");
        }

        std::uint64_t event_count =
            limits.max_steps.value_or(std::numeric_limits<std::uint64_t>::max());
        if (limits.end_time_ns.has_value()) {
            std::uint64_t horizon_count = 0;
            if (domain.start_time_ns <= *limits.end_time_ns) {
                const auto duration =
                    static_cast<std::uint64_t>(*limits.end_time_ns - domain.start_time_ns);
                horizon_count = duration / static_cast<std::uint64_t>(domain.step_ns) + 1;
            }
            if (horizon_count < event_count) event_count = horizon_count;
        }
        const auto materialization_limit = limits.max_events < limits.max_pending_events
                                               ? limits.max_events
                                               : limits.max_pending_events;
        if (event_count > materialization_limit) {
            return scheduler_result_error<std::vector<SimulationEvent>>(
                ErrorCode::kResourceExhausted,
                "fixed-step clock exceeds event materialization budget");
        }

        std::vector<SimulationEvent> events;
        if (event_count > static_cast<std::uint64_t>(events.max_size())) {
            return scheduler_result_error<std::vector<SimulationEvent>>(
                ErrorCode::kResourceExhausted, "fixed-step clock exceeds vector capacity");
        }
        events.reserve(static_cast<std::size_t>(event_count));
        auto time = SimTime::from_nanoseconds(domain.start_time_ns);
        if (time.is_error()) {
            return Result<std::vector<SimulationEvent>>::Error(time.status());
        }
        for (std::uint64_t step = 0; step < event_count; ++step) {
            events.push_back(SimulationEvent{
                .event_id = domain.id + ":" + std::to_string(step),
                .target_node_id = domain.id,
                .target_pin_id = "clock",
                .time = time.value(),
                .priority = domain.priority,
                .sequence = 0,
                .payload = {},
                .payload_digest = {},
                .external = false,
            });
            if (step + 1 == event_count) break;
            auto next = time.value().checked_add(domain.step_ns);
            if (next.is_error()) {
                return Result<std::vector<SimulationEvent>>::Error(next.status());
            }
            time = std::move(next);
        }
        return Result<std::vector<SimulationEvent>>::Ok(std::move(events));
    } catch (...) {
        return scheduler_result_error<std::vector<SimulationEvent>>(
            ErrorCode::kResourceExhausted, "unable to generate fixed-step clock events");
    }
}

}  // namespace openocean::simulation
