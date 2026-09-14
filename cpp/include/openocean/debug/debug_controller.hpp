#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include "openocean/contracts/identifiers.hpp"
#include "openocean/core/field_path.hpp"
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"

namespace openocean::debug {

enum class DebugBreakpointKind : std::uint8_t { kBeforeNode = 0, kAfterNode, kEvent };
enum class DebugBoundaryKind : std::uint8_t {
    kBeforeNode = 0,
    kAfterNode,
    kBeforeEvent,
    kAfterEvent,
    kCallableEnter,
    kCallableReturn,
    kStateCommit,
    kStateRollback,
};
enum class DebugSessionState : std::uint8_t {
    kCreated = 0,
    kRunning,
    kPaused,
    kCompleted,
    kFailed,
    kCanceled,
};
enum class DebugPauseReason : std::uint8_t {
    kNone = 0,
    kBreakpoint,
    kStepComplete,
    kExplicitRequest,
    kDiagnosticFailure,
};
enum class DebugStepMode : std::uint8_t { kContinue = 0, kStepInto, kStepOver, kStepEvent };
enum class DebugWatchKind : std::uint8_t {
    kNodeInput = 0,
    kNodeOutput,
    kCallableParameter,
    kCallableReturn,
    kStateCell,
    kEventPayload,
};

[[nodiscard]] std::string_view to_string(DebugBreakpointKind value) noexcept;
[[nodiscard]] std::string_view to_string(DebugBoundaryKind value) noexcept;
[[nodiscard]] std::string_view to_string(DebugSessionState value) noexcept;
[[nodiscard]] std::string_view to_string(DebugPauseReason value) noexcept;
[[nodiscard]] std::string_view to_string(DebugStepMode value) noexcept;
[[nodiscard]] std::string_view to_string(DebugWatchKind value) noexcept;

struct DebugBreakpoint {
    std::string breakpoint_id;
    DebugBreakpointKind kind = DebugBreakpointKind::kBeforeNode;
    std::string asset_id;
    std::string call_site_path;
    std::string node_id;
    std::string interface_asset_id;
    std::string method_id;
};

struct DebugWatch {
    std::string watch_id;
    DebugWatchKind kind = DebugWatchKind::kNodeInput;
    std::string asset_id;
    std::string call_site_path;
    std::string node_id;
    std::string pin_id;
    std::string field_path;
    std::string state_id;
    std::string interface_asset_id;
    std::string method_id;
    std::optional<core::FieldPath> path{};
};

struct DebugBoundary {
    DebugBoundaryKind kind = DebugBoundaryKind::kBeforeNode;
    std::string asset_id;
    std::string call_site_path;
    std::string node_id;
    std::string interface_asset_id;
    std::string method_id;
    bool cache_hit = false;
    std::string frame_id{};
};

// Typed identity, independent of reporting delimiters in any component.
struct DebugBoundaryKey {
    DebugBoundaryKind kind = DebugBoundaryKind::kBeforeNode;
    std::string asset_id;
    std::string call_site_path;
    contracts::NodeId node_id;
    std::string interface_asset_id;
    contracts::MethodId method_id;
    contracts::FrameId frame_id;
    auto operator<=>(const DebugBoundaryKey&) const = default;
};

struct DebugCallFrame {
    std::string frame_id;
    std::string asset_id;
    std::string asset_digest;
    std::string call_site_path;
    std::string current_node_id;
    std::string source_node_id{};
};

struct DebugWatchValue {
    std::string watch_id;
    std::string type_id;
    std::string schema_id;
    std::string preview;
    std::string digest;
    std::size_t bytes = 0;
    bool truncated = false;
    bool pending = false;
    std::map<std::string, std::string> attributes;
};

struct DebugSessionConfig {
    std::string debug_session_id;
    std::string run_id;
    std::vector<DebugBreakpoint> breakpoints;
    std::vector<DebugWatch> watches;
    std::size_t max_breakpoints = 256;
    std::size_t max_watches = 64;
    std::size_t max_watch_preview_bytes = 4096;
    std::chrono::milliseconds pause_timeout{std::chrono::minutes(30)};
};

struct DebugSessionStatus {
    std::string debug_session_id;
    std::string run_id;
    DebugSessionState state = DebugSessionState::kCreated;
    DebugPauseReason pause_reason = DebugPauseReason::kNone;
    DebugStepMode step_mode = DebugStepMode::kContinue;
    std::string breakpoint_id;
    DebugBoundary boundary;
    std::uint64_t command_sequence = 0;
    std::uint64_t breakpoint_hit_count = 0;
    std::string message;
};

class DebugController final {
public:
    [[nodiscard]] static Result<std::shared_ptr<DebugController>> create(DebugSessionConfig config);

    [[nodiscard]] Status start();
    [[nodiscard]] Status on_boundary(const DebugBoundary& boundary);
    [[nodiscard]] Status continue_execution();
    [[nodiscard]] Status step_into();
    [[nodiscard]] Status step_over();
    [[nodiscard]] Status step_event();
    [[nodiscard]] Status cancel();
    void complete(bool succeeded, std::string message = {});

    [[nodiscard]] Status set_breakpoints(std::vector<DebugBreakpoint> values);
    [[nodiscard]] Status set_watches(std::vector<DebugWatch> values);
    [[nodiscard]] DebugSessionStatus status() const;
    [[nodiscard]] DebugSessionConfig config() const;

    void push_call_frame(DebugCallFrame frame);
    void update_current_node(std::string frame_id, std::string node_id);
    void pop_call_frame(std::string_view frame_id);
    [[nodiscard]] std::vector<DebugCallFrame> call_stack() const;
    void set_watch_values(std::vector<DebugWatchValue> values);
    [[nodiscard]] std::vector<DebugWatchValue> watch_values() const;

private:
    explicit DebugController(DebugSessionConfig config);
    [[nodiscard]] bool should_pause_locked(const DebugBoundary& boundary,
                                           std::string& breakpoint_id);
    [[nodiscard]] Status resume_locked(DebugStepMode mode);

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    DebugSessionConfig config_;
    DebugSessionStatus status_;
    std::vector<DebugCallFrame> call_stack_;
    std::vector<DebugWatchValue> watch_values_;
    std::optional<DebugBoundaryKey> suppressed_boundary_;
    DebugBoundary step_origin_;
    std::string step_into_call_site_;
    std::string step_into_frame_;
};

}  // namespace openocean::debug
