/// @file task.cpp
/// @brief Task 和 TaskState 的实现。

#include "openocean/runtime/task.hpp"

namespace openocean {
namespace runtime {

const char* to_string(TaskState state) noexcept {
    switch (state) {
        case TaskState::kPending:
            return "Pending";
        case TaskState::kReady:
            return "Ready";
        case TaskState::kRunning:
            return "Running";
        case TaskState::kSucceeded:
            return "Succeeded";
        case TaskState::kFailed:
            return "Failed";
        case TaskState::kCancelled:
            return "Cancelled";
        case TaskState::kSkippedByCache:
            return "SkippedByCache";
        case TaskState::kPaused:
            return "Paused";
    }
    return "Unknown";
}

}  // namespace runtime
}  // namespace openocean
