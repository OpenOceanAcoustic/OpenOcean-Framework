/// @file test_task.cpp
/// @brief Task/TaskState 完整测试。

#include "openocean/runtime/task.hpp"
#include <catch2/catch_test_macros.hpp>

using namespace openocean::runtime;

TEST_CASE("TaskState: 所有状态有有效的字符串转换", "[runtime]") {
    REQUIRE(std::string(to_string(TaskState::kPending))   == "Pending");
    REQUIRE(std::string(to_string(TaskState::kReady))     == "Ready");
    REQUIRE(std::string(to_string(TaskState::kRunning))   == "Running");
    REQUIRE(std::string(to_string(TaskState::kSucceeded)) == "Succeeded");
    REQUIRE(std::string(to_string(TaskState::kFailed))    == "Failed");
    REQUIRE(std::string(to_string(TaskState::kCancelled)) == "Cancelled");
    REQUIRE(std::string(to_string(TaskState::kPaused)) == "Paused");
    REQUIRE(std::string(to_string(TaskState::kSkippedByCache)) == "SkippedByCache");
}

TEST_CASE("Task: 默认构造", "[runtime]") {
    Task t;
    REQUIRE(t.id == 0);
    REQUIRE(t.state == TaskState::kPending);
    REQUIRE(t.dependency_count == 0);
    REQUIRE(t.execute == nullptr);
    REQUIRE(t.node_name.empty());
}

TEST_CASE("Task: reset 钩子清理状态", "[runtime]") {
    Task t;
    t.id = 42;
    t.node_name = "test-node";
    t.state = TaskState::kRunning;
    t.dependency_count = 3;

    t.reset();

    REQUIRE(t.id == 0);
    REQUIRE(t.node_name.empty());
    REQUIRE(t.state == TaskState::kPending);
    REQUIRE(t.dependency_count == 0);
    REQUIRE(t.execute == nullptr);
}

TEST_CASE("Task: execute 回调可设置和调用", "[runtime]") {
    Task t;
    int value = 0;
    t.execute = [&] { value = 99; };
    t.execute();
    REQUIRE(value == 99);
}

TEST_CASE("Task: 状态转移模拟", "[runtime]") {
    Task t;
    // Pending → Ready
    t.state = TaskState::kReady;
    REQUIRE(t.state == TaskState::kReady);
    // Ready → Running
    t.state = TaskState::kRunning;
    REQUIRE(t.state == TaskState::kRunning);
    // Running → Succeeded
    t.state = TaskState::kSucceeded;
    REQUIRE(t.state == TaskState::kSucceeded);
}

TEST_CASE("Task: 失败路径", "[runtime]") {
    Task t;
    t.state = TaskState::kRunning;
    t.state = TaskState::kFailed;
    REQUIRE(t.state == TaskState::kFailed);
}

TEST_CASE("Task: 取消路径", "[runtime]") {
    Task t;
    t.state = TaskState::kPending;
    t.state = TaskState::kCancelled;
    REQUIRE(t.state == TaskState::kCancelled);
}

TEST_CASE("Task: 缓存跳过路径", "[runtime]") {
    Task t;
    t.state = TaskState::kSkippedByCache;
    REQUIRE(t.state == TaskState::kSkippedByCache);
}
