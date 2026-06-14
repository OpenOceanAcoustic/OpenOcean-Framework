/// @file logger.cpp
/// @brief Logger 和 LogSink 的实现。

#include "openocean/logging/logger.hpp"
#include "openocean/logging/log_sink.hpp"

#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace openocean {
namespace logging {

// =============================================================================
// ConsoleSink
// =============================================================================

void ConsoleSink::write(const LogEvent& event) {
    // 格式化时间戳
    auto t = std::chrono::system_clock::to_time_t(event.timestamp);
    std::tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif

    std::ostringstream line;
    line << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");

    // 级别标签
    switch (event.level) {
    case LogLevel::kDebug:   line << " [DEBUG] "; break;
    case LogLevel::kInfo:    line << " [INFO]  "; break;
    case LogLevel::kWarning: line << " [WARN]  "; break;
    case LogLevel::kError:   line << " [ERROR] "; break;
    case LogLevel::kFatal:   line << " [FATAL] "; break;
    }

    if (!event.run_id.empty()) {
        line << "[" << event.run_id << "] ";
    }
    if (!event.node_id.empty()) {
        line << "[" << event.node_id << "] ";
    }
    line << event.message;
    if (!event.source_file.empty()) {
        line << "  (" << event.source_file << ":" << event.source_line << ")";
    }
    line << '\n';

    // 输出到对应流
    auto& out = (event.level >= LogLevel::kWarning) ? std::cerr : std::cout;
    out << line.str();
}

void ConsoleSink::flush() {
    std::cout.flush();
    std::cerr.flush();
}

// =============================================================================
// FileSink
// =============================================================================

struct FileSink::Impl {
    std::ofstream file;
};

FileSink::FileSink(const std::string& filepath)
    : impl_(std::make_unique<Impl>())
{
    impl_->file.open(filepath, std::ios::out | std::ios::app);
}

FileSink::~FileSink() = default;

void FileSink::write(const LogEvent& event) {
    if (!impl_->file.is_open()) return;

    auto t = std::chrono::system_clock::to_time_t(event.timestamp);
    std::tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif

    impl_->file << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
    impl_->file << " [" << event.run_id << "] ";
    impl_->file << event.message << '\n';
}

void FileSink::flush() {
    if (impl_->file.is_open()) {
        impl_->file.flush();
    }
}

// =============================================================================
// Logger
// =============================================================================

void Logger::add_sink(std::unique_ptr<LogSink> sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    sinks_.push_back(std::move(sink));
}

void Logger::clear_sinks() {
    std::lock_guard<std::mutex> lock(mutex_);
    sinks_.clear();
}

void Logger::set_run_id(std::string run_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    run_id_ = std::move(run_id);
}

void Logger::clear_run_id() {
    std::lock_guard<std::mutex> lock(mutex_);
    run_id_.clear();
}

void Logger::log(LogLevel level, const std::string& message, const std::string& node_id) {
    if (static_cast<int>(level) < static_cast<int>(min_level_)) return;

    LogEvent event;
    event.timestamp = std::chrono::system_clock::now();
    event.level     = level;
    event.message   = message;
    event.node_id   = node_id;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        event.run_id = run_id_;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& sink : sinks_) {
        sink->write(event);
    }
}

void Logger::debug(const std::string& message, const std::string& node_id) {
    log(LogLevel::kDebug, message, node_id);
}
void Logger::info(const std::string& message, const std::string& node_id) {
    log(LogLevel::kInfo, message, node_id);
}
void Logger::warning(const std::string& message, const std::string& node_id) {
    log(LogLevel::kWarning, message, node_id);
}
void Logger::error(const std::string& message, const std::string& node_id) {
    log(LogLevel::kError, message, node_id);
}
void Logger::fatal(const std::string& message, const std::string& node_id) {
    log(LogLevel::kFatal, message, node_id);
}

}  // namespace logging
}  // namespace openocean
