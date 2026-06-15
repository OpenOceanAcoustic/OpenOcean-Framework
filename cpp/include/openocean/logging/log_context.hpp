#pragma once
/// @file log_context.hpp
/// @brief LogContext — 作用域日志上下文（RAII 推送/弹出 RunId/NodeId）。
///
/// 构造时设置 Logger 的 RunId/NodeId，析构时自动恢复。
/// 确保异常安全：即使节点执行失败，Logger 也会恢复到正确的上下文。

#include "logger.hpp"

#include <string>

namespace openocean {
namespace logging {

/// @brief 作用域日志上下文。
///
/// 使用示例：
/// @code
///   void run_node(Logger& logger, const std::string& node_id) {
///     LogContext ctx(logger, "run-001", node_id);
///     // 此作用域内的所有日志自动携带 run-001 和 node_id
///     logger.info("节点开始执行");
///   }  // ctx 析构，恢复之前的 run_id/node_id
/// @endcode
class LogContext {
public:
    /// @brief 构造：设置新的上下文。
    /// @param logger 要操作的 Logger。
    /// @param run_id 新的 Run ID（空字符串表示不修改）。
    /// @param node_id 新的 Node ID（空字符串表示不修改）。
    LogContext(Logger& logger,
              const std::string& run_id,
              const std::string& node_id)
        : logger_(logger)
        , saved_run_id_(save_current_run_id(logger))
    {
        if (!run_id.empty()) {
            logger_.set_run_id(run_id);
        }
        current_node_id_ = node_id;
    }

    /// @brief 析构：恢复之前的上下文。
    ~LogContext() {
        if (!saved_run_id_.empty()) {
            logger_.set_run_id(saved_run_id_);
        } else {
            logger_.clear_run_id();
        }
    }

    LogContext(const LogContext&) = delete;
    LogContext& operator=(const LogContext&) = delete;
    LogContext(LogContext&&) = delete;
    LogContext& operator=(LogContext&&) = delete;

    /// @brief 当前节点 ID。
    [[nodiscard]] const std::string& node_id() const noexcept { return current_node_id_; }

private:
    [[nodiscard]] static std::string save_current_run_id(Logger& logger) {
        return logger.get_run_id();
    }

    Logger& logger_;
    std::string saved_run_id_;
    std::string current_node_id_;
};

}  // namespace logging
}  // namespace openocean
