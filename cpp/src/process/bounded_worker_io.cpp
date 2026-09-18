#include "bounded_worker_io.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <numeric>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#include "openocean/process/process_lifecycle.hpp"
#include "openocean/process/process_pool.hpp"
namespace openocean::process::detail {
#ifdef _WIN32
void read_windows_stream(HANDLE handle, std::size_t max_bytes, bool split_lines,
                         std::deque<std::string>& lines, std::string& text, bool& truncated,
                         bool& closed, std::mutex& mutex, std::condition_variable& cv,
                         const std::atomic<bool>& stop) {
    std::array<char, 256> buffer{};
    std::string current;
    DWORD read_count = 0;
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    try {
        while (process::detail::wait_readable_bounded(handle, stop, drain_deadline) &&
               ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read_count,
                        nullptr) &&
               read_count > 0U) {
            std::lock_guard<std::mutex> lock(mutex);
            for (DWORD i = 0; i < read_count; ++i) {
                const char ch = buffer[static_cast<std::size_t>(i)];
                if (split_lines) {
                    if (ch == '\n') {
                        if (!current.empty() && current.back() == '\r') current.pop_back();
                        const auto queued_bytes =
                            std::accumulate(lines.begin(), lines.end(), current.size(),
                                            [](std::size_t total, const std::string& queued) {
                                                return total + queued.size() + 1U;
                                            });
                        if (lines.size() >= 64U || queued_bytes > max_bytes)
                            truncated = true;
                        else
                            lines.push_back(std::move(current));
                        current.clear();
                        cv.notify_all();
                    } else if (current.size() < max_bytes) {
                        current.push_back(ch);
                    } else {
                        truncated = true;
                        cv.notify_all();
                    }
                } else if (text.size() < max_bytes) {
                    text.push_back(ch);
                } else {
                    truncated = true;
                }
            }
        }
        if (split_lines && !current.empty()) {
            std::lock_guard<std::mutex> lock(mutex);
            const auto queued_bytes =
                std::accumulate(lines.begin(), lines.end(), current.size(),
                                [](std::size_t total, const std::string& queued) {
                                    return total + queued.size() + 1U;
                                });
            if (lines.size() >= 64U || queued_bytes > max_bytes)
                truncated = true;
            else
                lines.push_back(std::move(current));
            cv.notify_all();
        }
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex);
        truncated = true;
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        closed = true;
    }
    cv.notify_all();
}
#else
void read_posix_stream(int fd, std::size_t max_bytes, bool split_lines,
                       std::deque<std::string>& lines, std::string& text, bool& truncated,
                       bool& closed, std::mutex& mutex, std::condition_variable& cv,
                       const std::atomic<bool>& stop) {
    std::array<char, 256> buffer{};
    std::string current;
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    try {
        while (process::detail::wait_readable_bounded(fd, stop, drain_deadline)) {
            const ssize_t read_count = ::read(fd, buffer.data(), buffer.size());
            if (read_count <= 0) break;
            std::lock_guard<std::mutex> lock(mutex);
            for (ssize_t i = 0; i < read_count; ++i) {
                const char ch = buffer[static_cast<std::size_t>(i)];
                if (split_lines) {
                    if (ch == '\n') {
                        if (!current.empty() && current.back() == '\r') current.pop_back();
                        const auto queued_bytes =
                            std::accumulate(lines.begin(), lines.end(), current.size(),
                                            [](std::size_t total, const std::string& queued) {
                                                return total + queued.size() + 1U;
                                            });
                        if (lines.size() >= 64U || queued_bytes > max_bytes)
                            truncated = true;
                        else
                            lines.push_back(std::move(current));
                        current.clear();
                        cv.notify_all();
                    } else if (current.size() < max_bytes) {
                        current.push_back(ch);
                    } else {
                        truncated = true;
                        cv.notify_all();
                    }
                } else if (text.size() < max_bytes) {
                    text.push_back(ch);
                } else {
                    truncated = true;
                }
            }
        }
        if (split_lines && !current.empty()) {
            std::lock_guard<std::mutex> lock(mutex);
            const auto queued_bytes =
                std::accumulate(lines.begin(), lines.end(), current.size(),
                                [](std::size_t total, const std::string& queued) {
                                    return total + queued.size() + 1U;
                                });
            if (lines.size() >= 64U || queued_bytes > max_bytes)
                truncated = true;
            else
                lines.push_back(std::move(current));
            cv.notify_all();
        }
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex);
        truncated = true;
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        closed = true;
    }
    cv.notify_all();
    ::close(fd);
}
#endif
}  // namespace openocean::process::detail
