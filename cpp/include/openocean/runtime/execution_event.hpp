#pragma once
/// @file execution_event.hpp
/// @brief ExecutionEvent — 运行时事件（状态变更、缓存命中、错误等）。

#include "task.hpp"

#include <chrono>
#include <string>

namespace openocean {
namespace runtime {

/// @brief 运行时事件。
struct ExecutionEvent {
    enum class Type : int {
        kTaskStarted,
        kTaskCompleted,
        kTaskFailed,
        kTaskCancelled,
        kTaskSkippedByCache,
        kTaskSkippedByResume,
        kTaskSkippedByControl,
        kControlOutcomeRouted,
        kGraphTerminalEntered,
        kRunStarted,
        kRunCompleted,
        kRunFailed,
        kRunCancelled,
        kRunPaused,
    };

    Type type = Type::kRunStarted;
    TaskId task_id = 0;
    std::string run_id;
    std::string graph_id;
    std::string plan_id;
    std::string node_id;
    std::string manifest_node_id;
    std::string plugin_id;
    std::string schema_id;
    std::string type_id;
    std::string adapter_id;
    std::string dataset_mapping_id;
    std::string node_name;
    std::string message;
    std::string outcome_id;
    std::string outcome_class;
    std::string route_kind;
    std::string target_node_id;
    std::string target_pin_id;
    bool failure_handled = false;
    std::chrono::system_clock::time_point timestamp{};
};

}  // namespace runtime
}  // namespace openocean
