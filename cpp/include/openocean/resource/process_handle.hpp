#pragma once
/// @file process_handle.hpp
/// @brief ProcessHandle — 外部进程句柄（轻量，Phase 1 MVP）。
///
/// Phase 1 阶段仅定义接口骨架；完整的进程管理（超时、stdin/stdout 桥接）
/// 将在 M08 Command Runtime 中实现。

#include <chrono>
#include <cstdint>
#include <string>

namespace openocean {
namespace resource {

/// @brief 外部进程的退出信息。
struct ProcessResult {
    int exit_code = -1;           ///< 进程退出码
    bool timed_out = false;       ///< 是否因超时被终止
    std::string stdout_data;      ///< 捕获的标准输出
    std::string stderr_data;      ///< 捕获的标准错误输出
};

/// @brief 外部进程句柄（骨架）。
///
/// Phase 1 MVP 不实现实际进程启动；提供类型定义供 ResourceManager 持有。
/// 完整实现在 Phase 4 (M08 Command Runtime) 中完成。
class ProcessHandle {
public:
    ProcessHandle() = default;
    ~ProcessHandle() = default;

    ProcessHandle(ProcessHandle&&) noexcept = default;
    ProcessHandle& operator=(ProcessHandle&&) noexcept = default;

    ProcessHandle(const ProcessHandle&) = delete;
    ProcessHandle& operator=(const ProcessHandle&) = delete;

    /// @brief 进程 ID（0 表示无效句柄）。
    [[nodiscard]] std::uint64_t pid() const noexcept { return pid_; }

    /// @brief 是否仍在运行。
    [[nodiscard]] bool running() const noexcept { return running_; }

    /// @brief 等待进程退出（带超时）。
    [[nodiscard]] ProcessResult wait(std::chrono::milliseconds timeout);

private:
    std::uint64_t pid_ = 0;
    bool running_ = false;
};

}  // namespace resource
}  // namespace openocean
