#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/concurrency/pause_token.hpp"

namespace openocean::control {

inline constexpr std::string_view kStopReasonCompleted = "completed";
inline constexpr std::string_view kStopReasonInputExhausted = "input_exhausted";
inline constexpr std::string_view kStopReasonPredicateFalse = "predicate_false";
inline constexpr std::string_view kStopReasonMaxIterations = "max_iterations";
inline constexpr std::string_view kStopReasonMaxElapsed = "max_elapsed";
inline constexpr std::string_view kStopReasonCancelled = "cancelled";
inline constexpr std::string_view kStopReasonPaused = "paused";
inline constexpr std::string_view kStopReasonFailed = "failed";

template <typename T>
using ControlResult = Result<T>;

enum class ControlValueKind : std::uint8_t {
    kNull = 0,
    kBool,
    kInt64,
    kDouble,
    kString,
};

class ControlValue {
public:
    using Storage = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

    ControlValue() = default;

    [[nodiscard]] static ControlValue null() noexcept;
    [[nodiscard]] static ControlValue from_bool(bool value) noexcept;
    [[nodiscard]] static ControlValue from_int64(std::int64_t value) noexcept;
    [[nodiscard]] static ControlValue from_double(double value) noexcept;
    [[nodiscard]] static ControlValue from_string(std::string value) noexcept;

    [[nodiscard]] ControlValueKind kind() const noexcept;
    [[nodiscard]] bool is_null() const noexcept;
    [[nodiscard]] bool as_bool() const noexcept;
    [[nodiscard]] std::int64_t as_int64() const;
    [[nodiscard]] double as_double() const noexcept;
    [[nodiscard]] const std::string& as_string() const noexcept;
    [[nodiscard]] std::string describe() const;

    [[nodiscard]] const Storage& storage() const noexcept { return value_; }

private:
    explicit ControlValue(Storage value) noexcept;

    Storage value_;
};

using ControlMap = std::map<std::string, ControlValue>;

[[nodiscard]] nlohmann::json control_value_to_json(const ControlValue& value);
[[nodiscard]] ControlResult<ControlValue> control_value_from_json(const nlohmann::json& json);
[[nodiscard]] nlohmann::json control_map_to_json(const ControlMap& values);
[[nodiscard]] ControlResult<ControlMap> control_map_from_json(const nlohmann::json& json);

enum class ControlRunStatus : std::uint8_t {
    kRunning = 0,
    kCompleted,
    kStopped,
    kCancelled,
    kPaused,
    kFailed,
};

class IterationState {
public:
    explicit IterationState(std::string node_id);

    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] ControlRunStatus status() const noexcept { return status_; }
    [[nodiscard]] std::size_t iterations() const noexcept { return iterations_; }
    [[nodiscard]] const std::string& stop_reason() const noexcept { return stop_reason_; }
    [[nodiscard]] std::chrono::steady_clock::time_point started_at() const noexcept {
        return started_at_;
    }
    [[nodiscard]] std::chrono::milliseconds elapsed() const noexcept;

    void record_iteration();
    void mark_completed(std::string reason = std::string(kStopReasonCompleted));
    void mark_stopped(std::string reason);
    void mark_cancelled();
    void mark_paused(std::string reason = std::string(kStopReasonPaused));
    void mark_failed(std::string reason = std::string(kStopReasonFailed));

    void set_attribute(std::string key, std::string value);
    [[nodiscard]] std::string attribute(std::string_view key) const;
    [[nodiscard]] const std::map<std::string, std::string>& attributes() const noexcept {
        return attributes_;
    }

private:
    std::string node_id_;
    ControlRunStatus status_ = ControlRunStatus::kRunning;
    std::size_t iterations_ = 0;
    std::string stop_reason_;
    std::chrono::steady_clock::time_point started_at_;
    std::map<std::string, std::string> attributes_;
};

struct ControlRunOptions {
    std::size_t max_iterations = 1024;
    std::optional<std::chrono::milliseconds> max_elapsed;
    std::optional<concurrency::CancellationToken> cancellation;
    std::optional<concurrency::PauseToken> pause;
};

struct StopDecision {
    bool should_stop = false;
    ControlRunStatus status = ControlRunStatus::kRunning;
    std::string reason;
};

class StopCondition {
public:
    explicit StopCondition(ControlRunOptions options = {});

    [[nodiscard]] Status validate(std::string_view node_id) const noexcept;
    [[nodiscard]] StopDecision evaluate(const IterationState& state) const noexcept;

private:
    ControlRunOptions options_;
};

struct ControlFlowResult {
    ControlRunStatus status = ControlRunStatus::kCompleted;
    std::string stop_reason = std::string(kStopReasonCompleted);
    IterationState state;
    std::vector<ControlValue> outputs;
};

struct ForEachItem {
    std::size_t index = 0;
    ControlValue value;
};

class IfNode {
public:
    using Branch = std::function<ControlResult<ControlValue>()>;

    explicit IfNode(std::string node_id);

    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] ControlResult<ControlValue> execute(bool condition, const Branch& then_branch,
                                                      const Branch& else_branch) const;

private:
    std::string node_id_;
};

class ForEachNode {
public:
    using Body = std::function<ControlResult<ControlValue>(const ForEachItem&)>;

    explicit ForEachNode(std::string node_id);

    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] ControlResult<ControlFlowResult> execute(const std::vector<ControlValue>& values,
                                                           const Body& body,
                                                           ControlRunOptions options = {}) const;

private:
    std::string node_id_;
};

class WhileNode {
public:
    using Predicate = std::function<ControlResult<bool>(const IterationState&)>;
    using Body = std::function<Status(IterationState&)>;

    explicit WhileNode(std::string node_id);

    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] ControlResult<ControlFlowResult> execute(const Predicate& predicate,
                                                           const Body& body,
                                                           ControlRunOptions options = {}) const;

private:
    std::string node_id_;
};

struct SubWorkflowResult {
    std::string workflow_id;
    ControlMap outputs;
    IterationState state;
};

class SubWorkflowNode {
public:
    using Handler = std::function<ControlResult<ControlMap>(const ControlMap&, IterationState&)>;

    SubWorkflowNode(std::string node_id, std::string workflow_id);

    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] const std::string& workflow_id() const noexcept { return workflow_id_; }
    [[nodiscard]] ControlResult<SubWorkflowResult> execute(const ControlMap& inputs,
                                                           const Handler& handler) const;

private:
    std::string node_id_;
    std::string workflow_id_;
};

}  // namespace openocean::control
