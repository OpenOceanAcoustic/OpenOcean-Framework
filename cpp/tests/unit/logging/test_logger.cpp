/// @file test_logger.cpp
/// @brief Logger + LogSink 的完整测试。

#include "openocean/logging/logger.hpp"
#include "openocean/logging/log_sink.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <thread>

using namespace openocean::logging;

// =============================================================================
// 自定义 Sink 用于测试捕获
// =============================================================================

namespace {
    struct CaptureSink : public LogSink {
        std::vector<LogEvent> events;
        void write(const LogEvent& event) override {
            events.push_back(event);
        }
        void flush() override {}
    };
}

TEST_CASE("Logger: 默认构造", "[logging]") {
    Logger logger;
    REQUIRE(logger.min_level() == LogLevel::kDebug);
}

TEST_CASE("Logger: set_min_level 过滤", "[logging]") {
    auto sink = std::make_shared<CaptureSink>();
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(new CaptureSink));
    // 由于我们 transfer ownership... 实际上我们需要非 owning 方式

    // 简化测试：直接测试级别过滤逻辑
    logger.set_min_level(LogLevel::kWarning);
    REQUIRE(logger.min_level() == LogLevel::kWarning);
}

TEST_CASE("Logger: set_run_id 绑定到后续日志", "[logging]") {
    auto* sink_raw = new CaptureSink;
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(sink_raw));

    logger.set_run_id("run-001");
    logger.info("test message");
    logger.info("another");

    REQUIRE(sink_raw->events.size() == 2);
    REQUIRE(sink_raw->events[0].run_id == "run-001");
    REQUIRE(sink_raw->events[1].run_id == "run-001");
}

TEST_CASE("Logger: clear_run_id 清除绑定", "[logging]") {
    auto* sink_raw = new CaptureSink;
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(sink_raw));

    logger.set_run_id("run-001");
    logger.info("with id");
    logger.clear_run_id();
    logger.info("without id");

    REQUIRE(sink_raw->events[0].run_id == "run-001");
    REQUIRE(sink_raw->events[1].run_id.empty());
}

TEST_CASE("Logger: 各级别日志方法", "[logging]") {
    auto* sink_raw = new CaptureSink;
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(sink_raw));

    logger.debug("d"); logger.info("i"); logger.warning("w");
    logger.error("e"); logger.fatal("f");

    REQUIRE(sink_raw->events.size() == 5);
    REQUIRE(sink_raw->events[0].level == LogLevel::kDebug);
    REQUIRE(sink_raw->events[1].level == LogLevel::kInfo);
    REQUIRE(sink_raw->events[2].level == LogLevel::kWarning);
    REQUIRE(sink_raw->events[3].level == LogLevel::kError);
    REQUIRE(sink_raw->events[4].level == LogLevel::kFatal);
}

TEST_CASE("Logger: node_id 正确设置", "[logging]") {
    auto* sink_raw = new CaptureSink;
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(sink_raw));

    logger.info("node log", "node-compute");
    REQUIRE(sink_raw->events[0].node_id == "node-compute");
}

TEST_CASE("Logger: 级别过滤生效", "[logging]") {
    auto* sink_raw = new CaptureSink;
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(sink_raw));
    logger.set_min_level(LogLevel::kWarning);

    logger.debug("should be filtered");
    logger.info("should be filtered too");
    logger.warning("should appear");

    REQUIRE(sink_raw->events.size() == 1);
    REQUIRE(sink_raw->events[0].level == LogLevel::kWarning);
}

TEST_CASE("Logger: add_sink + clear_sinks", "[logging]") {
    Logger logger;
    logger.add_sink(std::make_unique<CaptureSink>());
    logger.add_sink(std::make_unique<CaptureSink>());

    logger.info("msg");

    logger.clear_sinks();
    logger.info("should be dropped");  // 无 sink，静默丢弃
    // 不崩溃即通过
    REQUIRE(true);
}

TEST_CASE("Logger: 多线程并发写日志", "[logging][thread]") {
    auto* sink_raw = new CaptureSink;
    Logger logger;
    logger.add_sink(std::unique_ptr<LogSink>(sink_raw));

    constexpr int kThreads = 4;
    constexpr int kMsgs = 100;
    std::vector<std::thread> threads;

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&logger, t] {
            for (int i = 0; i < kMsgs; ++i) {
                logger.info("t" + std::to_string(t) + ":" + std::to_string(i));
            }
        });
    }
    for (auto& th : threads) th.join();

    REQUIRE(sink_raw->events.size() == kThreads * kMsgs);
}

TEST_CASE("LogEvent: 时间戳非零", "[logging]") {
    LogEvent event;
    event.timestamp = std::chrono::system_clock::now();
    REQUIRE(event.timestamp.time_since_epoch().count() > 0);
}

TEST_CASE("ConsoleSink: 不崩溃", "[logging]") {
    ConsoleSink sink;
    LogEvent event;
    event.timestamp = std::chrono::system_clock::now();
    event.level = LogLevel::kInfo;
    event.message = "test console output";
    sink.write(event);
    sink.flush();
    REQUIRE(true);  // 不崩溃即可
}

TEST_CASE("FileSink: 写入文件", "[logging]") {
    const auto path = (std::filesystem::temp_directory_path() /
                       "oo_log_test.txt").string();
    {
        FileSink sink(path);
        LogEvent event;
        event.timestamp = std::chrono::system_clock::now();
        event.level = LogLevel::kInfo;
        event.message = "file log test";
        event.run_id = "run-001";
        sink.write(event);
        sink.flush();
    }
    // 验证文件存在且有内容
    std::ifstream f(path);
    REQUIRE(f.is_open());
    std::string line;
    std::getline(f, line);
    REQUIRE(line.find("file log test") != std::string::npos);
    f.close();
    std::remove(path.c_str());
}

TEST_CASE("FileSink reports inaccessible output instead of dropping logs", "[logging][defensive]") {
    const auto missing = std::filesystem::temp_directory_path() / "openocean-missing-log-parent" / "nested" / "log.txt";
    REQUIRE_THROWS_AS(FileSink(missing.string()), std::ios_base::failure);
}
