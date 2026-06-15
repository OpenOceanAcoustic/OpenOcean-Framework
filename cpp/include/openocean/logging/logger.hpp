#pragma once
/// @file logger.hpp
/// @brief Logger — 结构化日志记录器。
///
/// 设计原则（来自基础设施设计评审 §10）：
///   - 日志绑定 RunId 和 NodeId。
///   - 日志分层：系统、运行、节点、插件、外部 EXE。
///   - 支持多 Sink 同时写入（控制台 + 文件）。

#include "log_event.hpp"
#include "log_sink.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace openocean {
namespace logging {

/// @brief 线程安全的结构化日志记录器。
///
/// 使用方式：
/// @code
///   Logger logger;
///   logger.add_sink(std::make_unique<ConsoleSink>());
///   logger.set_run_id("run-001");
///   logger.info("DAG 执行开始");
///   logger.error("节点执行失败", "node-bellhop");
/// @endcode
class Logger {
public:
    Logger() = default;

    // -------------------------------------------------------------------------
    // Sink 管理
    // -------------------------------------------------------------------------

    /// @brief 添加一个输出 sink（接管所有权）。
    void add_sink(std::unique_ptr<LogSink> sink);

    /// @brief 移除所有 sink。
    void clear_sinks();

    // -------------------------------------------------------------------------
    // 上下文
    // -------------------------------------------------------------------------

    /// @brief 设置当前 Run ID（后续日志自动附带）。
    void set_run_id(std::string run_id);

    /// @brief 清除 Run ID。
    void clear_run_id();

    // -------------------------------------------------------------------------
    // 日志方法
    // -------------------------------------------------------------------------

    void debug(const std::string& message, const std::string& node_id = "");
    void info(const std::string& message, const std::string& node_id = "");
    void warning(const std::string& message, const std::string& node_id = "");
    void error(const std::string& message, const std::string& node_id = "");
    void fatal(const std::string& message, const std::string& node_id = "");

    /// @brief 获取当前日志级别阈值（低于此级别的消息被丢弃）。
    [[nodiscard]] LogLevel min_level() const noexcept { return min_level_; }

    /// @brief 设置日志级别阈值。
    void set_min_level(LogLevel level) noexcept { min_level_ = level; }

    /// @brief 获取当前 Run ID（供 LogContext 在析构时恢复）。
    [[nodiscard]] std::string get_run_id() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return run_id_;
    }

private:
    /// @brief 内部写入实现。
    void log(LogLevel level, const std::string& message, const std::string& node_id);

    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<LogSink>> sinks_;
    std::string run_id_;
    LogLevel min_level_ = LogLevel::kDebug;
};

}  // namespace logging
}  // namespace openocean
