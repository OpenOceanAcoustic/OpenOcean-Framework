#include "openocean/simulation/contracts.hpp"

#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

namespace openocean::simulation {
namespace {

[[nodiscard]] Status invalid(std::string message, std::string field) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message), "simulation.contract", {},
                         {}, std::move(field),
                         "Use bounded non-negative deterministic simulation values.");
}

[[nodiscard]] bool valid_id(std::string_view value) noexcept {
    return !value.empty() && value.size() <= 128U && value.find('\0') == std::string_view::npos;
}

}  // namespace

Result<SimTime> SimTime::from_nanoseconds(std::int64_t value) {
    if (value < 0)
        return Result<SimTime>::Error(
            invalid("simulation time cannot be negative", "simulation_time_ns"));
    return Result<SimTime>::Ok(SimTime(value));
}

Result<SimTime> SimTime::checked_add(std::int64_t duration_ns) const {
    if ((duration_ns > 0 &&
         nanoseconds_ > std::numeric_limits<std::int64_t>::max() - duration_ns) ||
        (duration_ns < 0 && duration_ns < -nanoseconds_)) {
        return Result<SimTime>::Error(
            invalid("simulation time arithmetic overflows or becomes negative", "duration_ns"));
    }
    return from_nanoseconds(nanoseconds_ + duration_ns);
}

std::string_view to_string(TimeDomainMode value) noexcept {
    if (value == TimeDomainMode::kFixedStep) return "fixed_step";
    if (value == TimeDomainMode::kDiscreteEvent) return "discrete_event";
    return "unknown";
}
std::string_view to_string(NodeExecutionMode value) noexcept {
    switch (value) {
        case NodeExecutionMode::kBatch:
            return "batch";
        case NodeExecutionMode::kEventDriven:
            return "event_driven";
        case NodeExecutionMode::kFixedStep:
            return "fixed_step";
        case NodeExecutionMode::kUnknown:
            return "unknown";
    }
    return "batch";
}
std::string_view to_string(StateCachePolicy value) noexcept {
    switch (value) {
        case StateCachePolicy::kDisabled:
            return "disabled";
        case StateCachePolicy::kStateless:
            return "stateless";
        case StateCachePolicy::kStateDigest:
            return "state_digest";
        case StateCachePolicy::kUnknown:
            return "unknown";
    }
    return "disabled";
}
TimeDomainMode time_domain_mode_from_string(std::string_view value) noexcept {
    if (value == "fixed_step") return TimeDomainMode::kFixedStep;
    if (value == "discrete_event") return TimeDomainMode::kDiscreteEvent;
    return TimeDomainMode::kUnknown;
}
NodeExecutionMode node_execution_mode_from_string(std::string_view value) noexcept {
    if (value == "event_driven") return NodeExecutionMode::kEventDriven;
    if (value == "fixed_step") return NodeExecutionMode::kFixedStep;
    if (value == "batch") return NodeExecutionMode::kBatch;
    return NodeExecutionMode::kUnknown;
}
StateCachePolicy state_cache_policy_from_string(std::string_view value) noexcept {
    if (value == "stateless") return StateCachePolicy::kStateless;
    if (value == "state_digest") return StateCachePolicy::kStateDigest;
    if (value == "disabled") return StateCachePolicy::kDisabled;
    return StateCachePolicy::kUnknown;
}

Status TimeDomainSpec::validate() const {
    if (mode == TimeDomainMode::kUnknown) {
        return invalid("time domain mode is unknown", "time_domains.mode");
    }
    if (!valid_id(id)) return invalid("time domain id is invalid", "time_domains.id");
    if (start_time_ns < 0) return invalid("time domain start cannot be negative", "start_time_ns");
    if (mode == TimeDomainMode::kFixedStep && step_ns <= 0) {
        return invalid("fixed-step time domain requires a positive step", "step_ns");
    }
    if (mode == TimeDomainMode::kDiscreteEvent && step_ns != 0) {
        return invalid("discrete-event time domain cannot declare a step", "step_ns");
    }
    return Status::Ok();
}

Status SimulationLimits::validate() const {
    if (end_time_ns.has_value() && *end_time_ns < 0) {
        return invalid("simulation end time cannot be negative", "limits.end_time_ns");
    }
    if (max_steps.has_value() && *max_steps == 0) {
        return invalid("simulation max_steps must be positive", "limits.max_steps");
    }
    if (max_events == 0 || max_pending_events == 0 || max_zero_advance_events == 0) {
        return invalid("simulation safety budgets must be positive", "limits");
    }
    return Status::Ok();
}

Status SimulationSpec::validate() const {
    auto status = limits.validate();
    if (!status.ok()) return status;
    if (!enabled && !time_domains.empty()) {
        return invalid("disabled simulation cannot declare time domains", "simulation.enabled");
    }
    if (enabled && time_domains.empty()) {
        return invalid("enabled simulation requires at least one time domain", "time_domains");
    }
    std::set<std::string> ids;
    for (const auto& domain : time_domains) {
        status = domain.validate();
        if (!status.ok()) return status;
        if (!ids.insert(domain.id).second) {
            return invalid("simulation time domain id is duplicated", "time_domains.id");
        }
    }
    return Status::Ok();
}

const TimeDomainSpec* SimulationSpec::find_time_domain(std::string_view id) const noexcept {
    for (const auto& domain : time_domains)
        if (domain.id == id) return &domain;
    return nullptr;
}

Status NodeExecutionSpec::validate() const {
    if (mode == NodeExecutionMode::kUnknown) {
        return invalid("node execution mode is unknown", "execution.mode");
    }
    if (cache_policy == StateCachePolicy::kUnknown) {
        return invalid("node cache policy is unknown", "execution.cache_policy");
    }
    if (mode == NodeExecutionMode::kBatch && !time_domain_id.empty()) {
        return invalid("batch node cannot declare a time domain", "execution.time_domain_id");
    }
    if (mode != NodeExecutionMode::kBatch && !valid_id(time_domain_id)) {
        return invalid("scheduled node requires a time domain", "execution.time_domain_id");
    }
    if (!stateful && (checkpoint_capable || state_digest_capable ||
                      cache_policy == StateCachePolicy::kStateDigest)) {
        return invalid("stateless node cannot declare state capabilities", "execution.stateful");
    }
    if (stateful && cache_policy == StateCachePolicy::kStateless) {
        return invalid("stateful node cannot use stateless cache policy", "execution.cache_policy");
    }
    if (stateful && cache_policy == StateCachePolicy::kStateDigest &&
        (!deterministic || !checkpoint_capable || !state_digest_capable)) {
        return invalid("state cache requires deterministic digest and checkpoint capabilities",
                       "execution.cache_policy");
    }
    return Status::Ok();
}

void to_json(nlohmann::json& value, const TimeDomainSpec& spec) {
    value = nlohmann::json{{"id", spec.id},
                           {"mode", std::string(to_string(spec.mode))},
                           {"start_time_ns", spec.start_time_ns},
                           {"step_ns", spec.step_ns},
                           {"priority", spec.priority}};
}
void from_json(const nlohmann::json& value, TimeDomainSpec& spec) {
    spec.id = value.value("id", "");
    spec.mode = time_domain_mode_from_string(value.value("mode", "discrete_event"));
    spec.start_time_ns = value.value("start_time_ns", std::int64_t{0});
    spec.step_ns = value.value("step_ns", std::int64_t{0});
    spec.priority = value.value("priority", std::int32_t{0});
}
void to_json(nlohmann::json& value, const SimulationLimits& limits) {
    value = nlohmann::json{{"max_events", limits.max_events},
                           {"max_pending_events", limits.max_pending_events},
                           {"max_zero_advance_events", limits.max_zero_advance_events}};
    if (limits.end_time_ns.has_value()) value["end_time_ns"] = *limits.end_time_ns;
    if (limits.max_steps.has_value()) value["max_steps"] = *limits.max_steps;
}
void from_json(const nlohmann::json& value, SimulationLimits& limits) {
    if (value.contains("end_time_ns") && value["end_time_ns"].is_number_integer()) {
        limits.end_time_ns = value["end_time_ns"].get<std::int64_t>();
    }
    if (value.contains("max_steps") && value["max_steps"].is_number_unsigned()) {
        limits.max_steps = value["max_steps"].get<std::uint64_t>();
    }
    limits.max_events = value.value("max_events", std::uint64_t{1'000'000});
    limits.max_pending_events = value.value("max_pending_events", std::uint64_t{65'536});
    limits.max_zero_advance_events = value.value("max_zero_advance_events", std::uint64_t{100'000});
}
void to_json(nlohmann::json& value, const SimulationSpec& spec) {
    value = nlohmann::json{
        {"enabled", spec.enabled}, {"time_domains", spec.time_domains}, {"limits", spec.limits}};
}
void from_json(const nlohmann::json& value, SimulationSpec& spec) {
    spec.enabled = value.value("enabled", false);
    spec.time_domains = value.value("time_domains", std::vector<TimeDomainSpec>{});
    spec.limits = value.value("limits", SimulationLimits{});
}
void to_json(nlohmann::json& value, const NodeExecutionSpec& spec) {
    value = nlohmann::json{{"mode", std::string(to_string(spec.mode))},
                           {"time_domain_id", spec.time_domain_id},
                           {"priority", spec.priority},
                           {"stateful", spec.stateful},
                           {"deterministic", spec.deterministic},
                           {"checkpoint_capable", spec.checkpoint_capable},
                           {"state_digest_capable", spec.state_digest_capable},
                           {"cache_policy", std::string(to_string(spec.cache_policy))}};
}
void from_json(const nlohmann::json& value, NodeExecutionSpec& spec) {
    spec.mode = node_execution_mode_from_string(value.value("mode", "batch"));
    spec.time_domain_id = value.value("time_domain_id", "");
    spec.priority = value.value("priority", std::int32_t{0});
    spec.stateful = value.value("stateful", false);
    spec.deterministic = value.value("deterministic", true);
    spec.checkpoint_capable = value.value("checkpoint_capable", false);
    spec.state_digest_capable = value.value("state_digest_capable", false);
    spec.cache_policy = state_cache_policy_from_string(value.value("cache_policy", "stateless"));
}

}  // namespace openocean::simulation
