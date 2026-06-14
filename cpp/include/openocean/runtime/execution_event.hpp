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
        kRunStarted,
        kRunCompleted,
        kRunCancelled,
    };

    Type type;
    TaskId task_id;
    std::string node_name;
    std::string message;
    std::chrono::system_clock::time_point timestamp;
};

}  // namespace runtime
}  // namespace openocean
