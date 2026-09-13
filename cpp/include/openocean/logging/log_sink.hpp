#pragma once
/// @file log_sink.hpp
/// @brief LogSink — 日志输出目标接口。

#include <memory>
#include <string>
#include <vector>

#include "log_event.hpp"

namespace openocean {
namespace logging {

/// @brief 日志输出目标抽象接口。
///
/// 内置实现：
///   - ConsoleSink: 输出到 stdout/stderr。
///   - FileSink: 输出到滚动日志文件。
///   - CallbackSink: 输出到用户提供的回调函数。
class LogSink {
public:
    virtual ~LogSink() = default;

    /// @brief 写入一条日志事件。
    virtual void write(const LogEvent& event) = 0;

    /// @brief 刷新缓冲。
    virtual void flush() = 0;
};

/// @brief 输出到 stdout（Info 及以下）和 stderr（Warning 及以上）的控制台日志 sink。
class ConsoleSink : public LogSink {
public:
    void write(const LogEvent& event) override;
    void flush() override;
};

/// @brief 输出到文件的日志 sink（简单实现，不滚动）。
class FileSink : public LogSink {
public:
    explicit FileSink(const std::string& filepath);
    ~FileSink() override;

    void write(const LogEvent& event) override;
    void flush() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace logging
}  // namespace openocean
