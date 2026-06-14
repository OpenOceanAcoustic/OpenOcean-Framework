#pragma once
/// @file log_event.hpp
/// @brief LogEvent — 单条日志记录。

#include <chrono>
#include <string>

namespace openocean {
namespace logging {

/// @brief 日志级别（与 diagnostics::Severity 对应但独立）。
enum class LogLevel : int {
    kDebug   = 0,
    kInfo    = 1,
    kWarning = 2,
    kError   = 3,
    kFatal   = 4,
};

/// @brief 单条日志事件。
struct LogEvent {
    std::chrono::system_clock::time_point timestamp;  ///< 时间戳
    LogLevel level = LogLevel::kInfo;                   ///< 级别
    std::string message;                                ///< 日志消息
    std::string run_id;                                 ///< 关联的运行 ID（可选）
    std::string node_id;                                ///< 关联的节点 ID（可选）
    std::string source_file;                            ///< 源码文件（可选）
    int source_line = 0;                                ///< 源码行号（可选）
};

}  // namespace logging
}  // namespace openocean
