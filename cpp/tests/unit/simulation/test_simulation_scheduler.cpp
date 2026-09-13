#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <string>
#include <vector>

#include "openocean/simulation/scheduler.hpp"

using namespace openocean;

namespace {

simulation::SimulationEvent event(std::string id, std::int64_t time_ns, std::int32_t priority = 0,
                                  std::uint64_t sequence = 0) {
    return simulation::SimulationEvent{
        .event_id = std::move(id),
        .target_node_id = "node",
        .target_pin_id = "pin",
        .time = simulation::SimTime::from_nanoseconds(time_ns).value(),
        .priority = priority,
        .sequence = sequence,
        .payload = {1, 2, 3},
        .payload_digest = "digest",
    };
}

simulation::SimulationLimits limits(std::uint64_t pending = 16) {
    simulation::SimulationLimits value;
    value.max_pending_events = pending;
    value.max_events = 100;
    value.max_zero_advance_events = 100;
    return value;
}

}  // namespace

TEST_CASE("scheduler orders events by time priority and sequence",
          "[unit][simulation][scheduler]") {
    simulation::DeterministicScheduler scheduler(limits());
    REQUIRE(scheduler.enqueue(event("late", 20, -5)).ok());
    REQUIRE(scheduler.enqueue(event("second", 10, 2)).ok());
    REQUIRE(scheduler.enqueue(event("first", 10, 1)).ok());

    REQUIRE(scheduler.pop_next().value().event_id == "first");
    REQUIRE(scheduler.pop_next().value().event_id == "second");
    REQUIRE(scheduler.pop_next().value().event_id == "late");
}

TEST_CASE("scheduler assigns and validates deterministic sequences",
          "[unit][simulation][scheduler][defensive]") {
    simulation::DeterministicScheduler scheduler(limits());
    auto assigned = event("assigned", 0);
    REQUIRE(scheduler.enqueue(assigned).ok());
    REQUIRE(assigned.sequence == 1);

    auto replay = event("replay", 0, 0, 8);
    REQUIRE(scheduler.enqueue(replay).ok());
    REQUIRE_FALSE(scheduler.enqueue(event("duplicate", 0, 0, 8)).ok());
    auto after_replay = event("after", 0);
    REQUIRE(scheduler.enqueue(after_replay).ok());
    REQUIRE(after_replay.sequence == 9);

    simulation::DeterministicScheduler exhausted(limits());
    REQUIRE(exhausted.enqueue(event("max", 0, 0, std::numeric_limits<std::uint64_t>::max())).ok());
    REQUIRE_FALSE(exhausted.enqueue(event("overflow", 0)).ok());
}

TEST_CASE("scheduler rejects invalid late bounded and over-horizon events",
          "[unit][simulation][scheduler][defensive]") {
    auto bounded = limits(1);
    bounded.end_time_ns = 10;
    simulation::DeterministicScheduler scheduler(bounded);
    REQUIRE_FALSE(scheduler.enqueue(event("", 0)).ok());
    auto empty_target = event("empty-target", 0);
    empty_target.target_node_id.clear();
    REQUIRE_FALSE(scheduler.enqueue(empty_target).ok());
    REQUIRE_FALSE(scheduler.enqueue(event("beyond", 11)).ok());
    REQUIRE(scheduler.enqueue(event("now", 5)).ok());
    REQUIRE_FALSE(scheduler.enqueue(event("full", 5)).ok());
    REQUIRE(scheduler.pop_next().ok());
    REQUIRE_FALSE(scheduler.enqueue(event("late", 4)).ok());
}

TEST_CASE("scheduler validates identifier shape and payload digest",
          "[unit][simulation][scheduler][defensive]") {
    simulation::DeterministicScheduler scheduler(limits());
    REQUIRE_FALSE(scheduler.enqueue(event(std::string(129, 'x'), 0)).ok());
    REQUIRE_FALSE(scheduler.enqueue(event(std::string("bad\0id", 6), 0)).ok());
    auto missing_digest = event("missing-digest", 0);
    missing_digest.payload_digest.clear();
    REQUIRE_FALSE(scheduler.enqueue(missing_digest).ok());
}

TEST_CASE("run loop collects emissions and checks pause and cancel at boundaries",
          "[unit][simulation][scheduler][run]") {
    simulation::DeterministicScheduler scheduler(limits());
    REQUIRE(scheduler.enqueue(event("root", 0)).ok());
    std::vector<std::string> processed;
    auto summary = scheduler.run(
        [&](const simulation::SimulationEvent& current)
            -> Result<std::vector<simulation::SimulationEvent>> {
            processed.push_back(current.event_id);
            if (current.event_id == "root") {
                return Result<std::vector<simulation::SimulationEvent>>::Ok({event("child", 1)});
            }
            return Result<std::vector<simulation::SimulationEvent>>::Ok({});
        },
        [&] { return processed.size() == 1; }, [] { return false; });
    REQUIRE(summary.ok());
    REQUIRE(summary.value().state == simulation::SimulationRunState::kPaused);
    REQUIRE(summary.value().processed_events == 1);
    REQUIRE(summary.value().emitted_events == 1);
    REQUIRE(scheduler.pending_events() == 1);

    auto cancelled = scheduler.run(
        [](const simulation::SimulationEvent&) -> Result<std::vector<simulation::SimulationEvent>> {
            return Result<std::vector<simulation::SimulationEvent>>::Ok({});
        },
        [] { return false; }, [] { return true; });
    REQUIRE(cancelled.value().state == simulation::SimulationRunState::kCancelled);
    REQUIRE(cancelled.value().processed_events == 0);
}

TEST_CASE("run loop enforces event and zero-advance budgets",
          "[unit][simulation][scheduler][budget]") {
    auto event_limited = limits();
    event_limited.max_events = 1;
    simulation::DeterministicScheduler scheduler(event_limited);
    REQUIRE(scheduler.enqueue(event("one", 0)).ok());
    REQUIRE(scheduler.enqueue(event("two", 1)).ok());
    auto exhausted = scheduler.run(
        [](const simulation::SimulationEvent&) -> Result<std::vector<simulation::SimulationEvent>> {
            return Result<std::vector<simulation::SimulationEvent>>::Ok({});
        });
    REQUIRE_FALSE(exhausted.ok());
    REQUIRE(exhausted.status().code() == ErrorCode::kResourceExhausted);

    auto zero_limited = limits();
    zero_limited.max_zero_advance_events = 1;
    simulation::DeterministicScheduler zero_scheduler(zero_limited);
    REQUIRE(zero_scheduler.enqueue(event("one", 0)).ok());
    REQUIRE(zero_scheduler.enqueue(event("two", 0)).ok());
    REQUIRE_FALSE(zero_scheduler
                      .run([](const simulation::SimulationEvent&)
                               -> Result<std::vector<simulation::SimulationEvent>> {
                          return Result<std::vector<simulation::SimulationEvent>>::Ok({});
                      })
                      .ok());
}

TEST_CASE("run loop admits each emitted event batch atomically",
          "[unit][simulation][scheduler][atomic]") {
    simulation::DeterministicScheduler scheduler(limits(1));
    REQUIRE(scheduler.enqueue(event("root", 0)).ok());
    auto result = scheduler.run(
        [](const simulation::SimulationEvent&) -> Result<std::vector<simulation::SimulationEvent>> {
            return Result<std::vector<simulation::SimulationEvent>>::Ok(
                {event("first", 1), event("second", 1)});
        });
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status().code() == ErrorCode::kResourceExhausted);
    REQUIRE(scheduler.pending_events() == 0);
}

TEST_CASE("fixed-step clock generation honors horizon max steps and overflow",
          "[unit][simulation][scheduler][clock]") {
    simulation::TimeDomainSpec domain{.id = "clock",
                                      .mode = simulation::TimeDomainMode::kFixedStep,
                                      .start_time_ns = 2,
                                      .step_ns = 3,
                                      .priority = -1};
    auto bounded = limits();
    bounded.end_time_ns = 8;
    auto clocks = simulation::schedule_clock_domain(domain, bounded);
    REQUIRE(clocks.ok());
    REQUIRE(clocks.value().size() == 3);
    REQUIRE(clocks.value()[2].time.nanoseconds() == 8);

    bounded.max_steps = 2;
    clocks = simulation::schedule_clock_domain(domain, bounded);
    REQUIRE(clocks.ok());
    REQUIRE(clocks.value().size() == 2);

    bounded.max_steps = 3;
    bounded.max_events = 2;
    auto over_event_budget = simulation::schedule_clock_domain(domain, bounded);
    REQUIRE_FALSE(over_event_budget.ok());
    REQUIRE(over_event_budget.status().code() == ErrorCode::kResourceExhausted);

    bounded.max_events = 100;
    bounded.max_pending_events = 2;
    REQUIRE_FALSE(simulation::schedule_clock_domain(domain, bounded).ok());

    domain.start_time_ns = std::numeric_limits<std::int64_t>::max() - 1;
    bounded.end_time_ns.reset();
    bounded.max_steps = 2;
    REQUIRE_FALSE(simulation::schedule_clock_domain(domain, bounded).ok());
}

TEST_CASE("scheduler snapshot restore preserves assigned event order",
          "[unit][simulation][scheduler][checkpoint]") {
    simulation::DeterministicScheduler scheduler(limits());
    auto first = event("first", 10, 1);
    auto second = event("second", 10, 2);
    REQUIRE(scheduler.enqueue(first).ok());
    REQUIRE(scheduler.enqueue(second).ok());
    const auto pending = scheduler.snapshot_pending_events();
    const auto next = scheduler.next_sequence();

    simulation::DeterministicScheduler restored(limits());
    REQUIRE(restored.restore(pending, next, std::nullopt).ok());
    REQUIRE(restored.pop_next().value().event_id == "first");
    REQUIRE(restored.pop_next().value().event_id == "second");
    CHECK_FALSE(restored.restore(pending, 0, std::nullopt).ok());
}
