#pragma once
/// @file contracts.hpp
/// @brief PBE-04 deterministic simulation authoring and runtime contracts.

#include "openocean/base/result.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::simulation {

class SimTime {
public:
    [[nodiscard]] static Result<SimTime> from_nanoseconds(std::int64_t value);
    [[nodiscard]] std::int64_t nanoseconds() const noexcept { return nanoseconds_; }
    [[nodiscard]] Result<SimTime> checked_add(std::int64_t duration_ns) const;
    [[nodiscard]] auto operator<=>(const SimTime&) const noexcept = default;

private:
    explicit SimTime(std::int64_t value) noexcept : nanoseconds_(value) {}
    std::int64_t nanoseconds_ = 0;
};

enum class TimeDomainMode : std::uint8_t {
    kDiscreteEvent = 0,
    kFixedStep,
    kUnknown,
};

enum class NodeExecutionMode : std::uint8_t {
    kBatch = 0,
    kEventDriven,
    kFixedStep,
    kUnknown,
};

enum class StateCachePolicy : std::uint8_t {
    kDisabled = 0,
    kStateless,
    kStateDigest,
    kUnknown,
};

[[nodiscard]] std::string_view to_string(TimeDomainMode value) noexcept;
[[nodiscard]] std::string_view to_string(NodeExecutionMode value) noexcept;
[[nodiscard]] std::string_view to_string(StateCachePolicy value) noexcept;
[[nodiscard]] TimeDomainMode time_domain_mode_from_string(std::string_view value) noexcept;
[[nodiscard]] NodeExecutionMode node_execution_mode_from_string(std::string_view value) noexcept;
[[nodiscard]] StateCachePolicy state_cache_policy_from_string(std::string_view value) noexcept;

struct TimeDomainSpec {
    std::string id;
    TimeDomainMode mode = TimeDomainMode::kDiscreteEvent;
    std::int64_t start_time_ns = 0;
    std::int64_t step_ns = 0;
    std::int32_t priority = 0;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] bool operator==(const TimeDomainSpec&) const noexcept = default;
};

struct SimulationLimits {
    std::optional<std::int64_t> end_time_ns;
    std::optional<std::uint64_t> max_steps;
    std::uint64_t max_events = 1'000'000;
    std::uint64_t max_pending_events = 65'536;
    std::uint64_t max_zero_advance_events = 100'000;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] bool operator==(const SimulationLimits&) const noexcept = default;
};

struct SimulationSpec {
    bool enabled = false;
    std::vector<TimeDomainSpec> time_domains;
    SimulationLimits limits;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] const TimeDomainSpec* find_time_domain(std::string_view id) const noexcept;
    [[nodiscard]] bool operator==(const SimulationSpec&) const noexcept = default;
};

struct NodeExecutionSpec {
    NodeExecutionMode mode = NodeExecutionMode::kBatch;
    std::string time_domain_id;
    std::int32_t priority = 0;
    bool stateful = false;
    bool deterministic = true;
    bool checkpoint_capable = false;
    bool state_digest_capable = false;
    StateCachePolicy cache_policy = StateCachePolicy::kStateless;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] bool operator==(const NodeExecutionSpec&) const noexcept = default;
};

void to_json(nlohmann::json& value, const TimeDomainSpec& spec);
void from_json(const nlohmann::json& value, TimeDomainSpec& spec);
void to_json(nlohmann::json& value, const SimulationLimits& limits);
void from_json(const nlohmann::json& value, SimulationLimits& limits);
void to_json(nlohmann::json& value, const SimulationSpec& spec);
void from_json(const nlohmann::json& value, SimulationSpec& spec);
void to_json(nlohmann::json& value, const NodeExecutionSpec& spec);
void from_json(const nlohmann::json& value, NodeExecutionSpec& spec);

}  // namespace openocean::simulation
