#include "openocean/app/openocean_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Status app_status(ErrorCode code, std::string message, std::string field_path,
                                std::string suggestion) {
    return Status::Error(code, std::move(message), "app.openocean_engine", {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] bool valid_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 128U) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.';
    });
}

[[nodiscard]] bool running(SessionLifecycle lifecycle) noexcept {
    return lifecycle == SessionLifecycle::kRunning || lifecycle == SessionLifecycle::kPausing;
}

[[nodiscard]] std::string event_type(runtime::ExecutionEvent::Type type) {
    switch (type) {
        case runtime::ExecutionEvent::Type::kTaskStarted:
            return "task_started";
        case runtime::ExecutionEvent::Type::kTaskCompleted:
            return "task_completed";
        case runtime::ExecutionEvent::Type::kTaskFailed:
            return "task_failed";
        case runtime::ExecutionEvent::Type::kTaskCancelled:
            return "task_cancelled";
        case runtime::ExecutionEvent::Type::kTaskSkippedByCache:
            return "task_skipped_by_cache";
        case runtime::ExecutionEvent::Type::kTaskSkippedByResume:
            return "task_skipped_by_resume";
        case runtime::ExecutionEvent::Type::kTaskSkippedByControl:
            return "task_skipped_by_control";
        case runtime::ExecutionEvent::Type::kControlOutcomeRouted:
            return "control_outcome_routed";
        case runtime::ExecutionEvent::Type::kGraphTerminalEntered:
            return "graph_terminal_entered";
        case runtime::ExecutionEvent::Type::kRunStarted:
            return "run_started";
        case runtime::ExecutionEvent::Type::kRunCompleted:
            return "run_completed";
        case runtime::ExecutionEvent::Type::kRunFailed:
            return "run_failed";
        case runtime::ExecutionEvent::Type::kRunCancelled:
            return "run_cancelled";
        case runtime::ExecutionEvent::Type::kRunPaused:
            return "run_paused";
    }
    return "unknown";
}

[[nodiscard]] SessionLifecycle lifecycle_from_result(const api::RunnerResult& result) noexcept {
    if (result.status == api::RunnerStatus::kSnapshotFailed ||
        result.status == api::RunnerStatus::kTraceFailed)
        return SessionLifecycle::kFailed;
    if (result.execution.paused > 0U) return SessionLifecycle::kPaused;
    if (result.execution.cancelled > 0U) return SessionLifecycle::kCancelled;
    if (result.ok()) {
        return SessionLifecycle::kCompleted;
    }
    return SessionLifecycle::kFailed;
}

[[nodiscard]] std::string make_run_id(std::string_view session_id) {
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::string(session_id) + "." + std::to_string(ticks);
}

[[nodiscard]] api::RunnerResult invalid_runner_result(std::string message, std::string field_path) {
    api::RunnerResult result;
    result.stage = api::RunnerStage::kRequestValidation;
    result.status = api::RunnerStatus::kInvalidRequest;
    auto diagnostic =
        diagnostics::Diagnostic::error("OO-APP-ENGINE-REQUEST-001", std::move(message));
    diagnostic.field_path = std::move(field_path);
    result.diagnostics.push_back(std::move(diagnostic));
    return result;
}
}  // namespace openocean::app::engine
