#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
namespace openocean::process {
// A loopback-only transport, owned by the host generation. It carries commands,
// not plugin execution. Platform handles and deadline I/O stay in Process.
class LocalControlChannel {
public:
    using Clock = std::chrono::steady_clock;
    static std::unique_ptr<LocalControlChannel> connect(std::uint16_t port,
                                                        Clock::time_point deadline);
    ~LocalControlChannel();
    LocalControlChannel(const LocalControlChannel&) = delete;
    LocalControlChannel& operator=(const LocalControlChannel&) = delete;
    // nullopt is an idle timeout or EOF; closed() distinguishes the two.
    std::optional<std::string> receive(std::size_t max_bytes, std::chrono::milliseconds timeout);
    void send(std::string_view line, Clock::time_point deadline);
    void shutdown() noexcept;
    bool closed() const noexcept;

private:
    struct Impl;
    explicit LocalControlChannel(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
// nullopt is an idle timeout; zero bytes is EOF. Intended for host pipe/file input.
std::optional<std::size_t> read_standard_input(std::span<char> bytes,
                                               LocalControlChannel::Clock::time_point deadline);
void close_standard_input() noexcept;
// Complete or fail within the deadline. Never blocks an Engine compute worker.
void write_standard_output(std::string_view bytes, LocalControlChannel::Clock::time_point deadline);
}  // namespace openocean::process
