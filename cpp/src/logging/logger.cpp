/// @file logger.cpp
/// @brief Logger 和 LogSink 的实现 — C++20 std::format。

#include "openocean/logging/logger.hpp"

#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>

#include "openocean/logging/log_sink.hpp"
#if __has_include(<format>)
#include <format>
#define OO_FORMAT ::std::format
#else
#include <sstream>
namespace {
inline std::string oo_format(const char* fmt) { return fmt; }
template <typename T>
std::string oo_format(const char* fmt, const T& a1) {
    std::ostringstream oss;
    oss << a1;
    return oss.str();
}
template <typename T1, typename T2>
std::string oo_format(const char* fmt, const T1& a1, const T2& a2) {
    std::ostringstream oss;
    oss << a1 << a2;
    return oss.str();
}
}  // namespace
#define OO_FORMAT oo_format
#endif

namespace openocean {
namespace logging {

namespace {
/// @brief 将 time_point 格式化为 "2026-06-14 23:59:59" 格式。
std::string format_time(const std::chrono::system_clock::time_point& tp) {
    auto t = std::chrono::system_clock::to_time_t(tp);
    std::tm tm_buf{};
#ifdef _WIN32
    if (localtime_s(&tm_buf, &t) != 0)
        throw std::runtime_error("Log timestamp is outside localtime range");
#else
    if (localtime_r(&t, &tm_buf) == nullptr)
        throw std::runtime_error("Log timestamp is outside localtime range");
#endif
    char buf[32]{};
    const auto count = std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
    if (count == 0) throw std::runtime_error("Log timestamp formatting failed");
    return std::string(buf, count);
}
}  // namespace

// =============================================================================
// ConsoleSink
// =============================================================================

void ConsoleSink::write(const LogEvent& event) {
    // 级别标签
    const char* level_str = "INFO";
    switch (event.level) {
        case LogLevel::kDebug:
            level_str = "DEBUG";
            break;
        case LogLevel::kInfo:
            level_str = "INFO";
            break;
        case LogLevel::kWarning:
            level_str = "WARN";
            break;
        case LogLevel::kError:
            level_str = "ERROR";
            break;
        case LogLevel::kFatal:
            level_str = "FATAL";
            break;
    }

    // C++20 std::format 构建日志行
    auto line = OO_FORMAT("{} [{}]", format_time(event.timestamp), level_str);
    if (!event.run_id.empty()) line += OO_FORMAT(" [{}]", event.run_id);
    if (!event.node_id.empty()) line += OO_FORMAT(" [{}]", event.node_id);
    line += OO_FORMAT(" {}", event.message);
    if (!event.source_file.empty()) {
        line += OO_FORMAT("  ({}:{})", event.source_file, event.source_line);
    }
    line += '\n';

    auto& out = (event.level >= LogLevel::kWarning) ? std::cerr : std::cout;
    out << line;
    if (!out) throw std::ios_base::failure("Console log write failed");
}

void ConsoleSink::flush() {
    std::cout.flush();
    std::cerr.flush();
    if (!std::cout || !std::cerr) throw std::ios_base::failure("Console log flush failed");
}

// =============================================================================
// FileSink
// =============================================================================

struct FileSink::Impl {
    std::ofstream file;
};

FileSink::FileSink(const std::string& filepath) : impl_(std::make_unique<Impl>()) {
    impl_->file.exceptions(std::ios::failbit | std::ios::badbit);
    impl_->file.open(filepath, std::ios::out | std::ios::app);
}

FileSink::~FileSink() = default;

void FileSink::write(const LogEvent& event) {
    impl_->file << OO_FORMAT("{} [{}] {}", format_time(event.timestamp), event.run_id,
                             event.message)
                << '\n';
}

void FileSink::flush() { impl_->file.flush(); }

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
    event.level = level;
    event.message = message;
    event.node_id = node_id;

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
