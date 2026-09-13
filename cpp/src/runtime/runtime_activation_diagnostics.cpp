#include "openocean/identity/execution_identity.hpp"
/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/base/status.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot_comparator.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/versioning/version_lock.hpp"

#include "runtime_activation_diagnostics.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
namespace detail {
void emit_runtime_diagnostic(RunContext& ctx, std::string code, std::string message,
                             std::string node_id, std::string pin_id, std::string field_path,
                             std::string suggestion) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = std::move(code);
    diagnostic.message = std::move(message);
    diagnostic.run_id = ctx.run_id();
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

void emit_runtime_warning(RunContext& ctx, std::string code, std::string message,
                          std::string node_id, std::string pin_id, std::string field_path,
                          std::string suggestion) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kWarning;
    diagnostic.code = std::move(code);
    diagnostic.message = std::move(message);
    diagnostic.run_id = ctx.run_id();
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

std::string runtime_contract_diagnostic_code(const Status& status) {
    if (status.code() == ErrorCode::kMissingDependency) {
        return "OO-RUNTIME-CONTRACT-003";
    }
    if (status.field_path().find("adapter_output") != std::string::npos) {
        return "OO-RUNTIME-CONTRACT-006";
    }
    if (status.field_path().find("adapters.") != std::string::npos ||
        status.field_path() == "contract_adapter_executor_registry") {
        return "OO-RUNTIME-CONTRACT-004";
    }
    return "OO-RUNTIME-CONTRACT-001";
}

void emit_runtime_contract_diagnostic(RunContext& ctx, const compiler::PlanNode& node,
                                      const Status& status) {
    emit_runtime_diagnostic(ctx, runtime_contract_diagnostic_code(status), status.message(),
                            status.node_id().empty() ? node.node_id : status.node_id(),
                            status.pin_id(), status.field_path(), status.suggestion());
}

bool has_pin(const compiler::PlanNode& node, const std::string& pin_id) {
    auto matches = [&](const compiler::PlanPinContract& pin) { return pin.pin_id == pin_id; };
    return std::any_of(node.inputs.begin(), node.inputs.end(), matches) ||
           std::any_of(node.outputs.begin(), node.outputs.end(), matches);
}

ExecutionResult reject_plan(RunContext& ctx, const compiler::ExecutionPlan& plan, std::string code,
                            std::string message, std::string node_id, std::string pin_id,
                            std::string field_path, std::string suggestion) {
    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    result.failed = 1;
    emit_runtime_diagnostic(ctx, std::move(code), std::move(message), std::move(node_id),
                            std::move(pin_id), std::move(field_path), std::move(suggestion));
    return result;
}


}  // namespace detail

}  // namespace openocean::runtime
