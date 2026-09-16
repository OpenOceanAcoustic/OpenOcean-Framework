#include "openocean/process/local_control_channel.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#endif
namespace openocean::process {
namespace {
using Clock = LocalControlChannel::Clock;
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
void close_socket(Socket socket) noexcept { closesocket(socket); }
void initialize_sockets() {
    struct Library {
        Library() {
            WSADATA data{};
            if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
                throw std::runtime_error("Local control socket initialization failed");
        }
        ~Library() { WSACleanup(); }
    };
    static Library library;
}
#else
using Socket = int;
constexpr Socket invalid_socket = -1;
void close_socket(Socket socket) noexcept { ::close(socket); }
void initialize_sockets() {}
#endif
bool wait_socket(Socket socket, bool writing, Clock::time_point deadline) {
    while (Clock::now() < deadline) {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        const int timeout = static_cast<int>(std::clamp<std::int64_t>(remaining, 1, 100));
#ifdef _WIN32
        WSAPOLLFD item{socket, static_cast<SHORT>(writing ? POLLWRNORM : POLLRDNORM), 0};
        const auto ready = WSAPoll(&item, 1, timeout);
#else
        pollfd item{socket, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
        const auto ready = ::poll(&item, 1, timeout);
        if (ready < 0 && errno == EINTR) continue;
#endif
        if (ready < 0) throw std::runtime_error("Local control poll failed");
        if (ready > 0) return true;
    }
    return false;
}
}  // namespace
struct LocalControlChannel::Impl {
    Socket socket = invalid_socket;
    std::atomic<bool> closed{};
    std::mutex write_mutex;
    std::string pending;
    std::optional<Clock::time_point> pending_since;
    ~Impl() {
        if (socket != invalid_socket) close_socket(socket);
    }
};
LocalControlChannel::LocalControlChannel(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
LocalControlChannel::~LocalControlChannel() { shutdown(); }
std::unique_ptr<LocalControlChannel> LocalControlChannel::connect(std::uint16_t port,
                                                                  Clock::time_point deadline) {
    if (!port) throw std::invalid_argument("Local control port must be nonzero");
    initialize_sockets();
    auto impl = std::make_unique<Impl>();
    impl->socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (impl->socket == invalid_socket)
        throw std::runtime_error("Local control socket creation failed");
#ifdef _WIN32
    u_long enabled = 1;
    if (ioctlsocket(impl->socket, FIONBIO, &enabled) != 0)
        throw std::runtime_error("Local control nonblocking setup failed");
#else
    const int flags = fcntl(impl->socket, F_GETFL, 0);
    if (flags < 0 || fcntl(impl->socket, F_SETFL, flags | O_NONBLOCK) < 0)
        throw std::runtime_error("Local control nonblocking setup failed");
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const auto connected =
        ::connect(impl->socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    if (connected != 0) {
#ifdef _WIN32
        const auto error = WSAGetLastError();
        if (error != WSAEWOULDBLOCK && error != WSAEINPROGRESS)
            throw std::runtime_error("Local control connection failed");
#else
        if (errno != EINPROGRESS) throw std::runtime_error("Local control connection failed");
#endif
        if (!wait_socket(impl->socket, true, deadline))
            throw std::runtime_error("Local control connection timed out");
        int error = 0;
#ifdef _WIN32
        int length = sizeof(error);
        if (getsockopt(impl->socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error),
                       &length) != 0 ||
            error != 0)
#else
        socklen_t length = sizeof(error);
        if (getsockopt(impl->socket, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0)
#endif
            throw std::runtime_error("Local control connection was refused");
    }
    return std::unique_ptr<LocalControlChannel>(new LocalControlChannel(std::move(impl)));
}
bool LocalControlChannel::closed() const noexcept { return impl_->closed.load(); }
void LocalControlChannel::shutdown() noexcept {
    if (impl_ && !impl_->closed.exchange(true)) {
#ifdef _WIN32
        ::shutdown(impl_->socket, SD_BOTH);
#else
        ::shutdown(impl_->socket, SHUT_RDWR);
#endif
    }
}
std::optional<std::string> LocalControlChannel::receive(std::size_t max_bytes,
                                                        std::chrono::milliseconds timeout) {
    if (!max_bytes || timeout.count() <= 0)
        throw std::invalid_argument("Control read limits must be positive");
    auto deadline = Clock::now() + timeout;
    if (impl_->pending_since) deadline = std::min(deadline, *impl_->pending_since + timeout);
    while (!closed()) {
        const auto newline = impl_->pending.find('\n');
        if (newline != std::string::npos) {
            if (newline > max_bytes) throw std::length_error("Control frame exceeds byte limit");
            auto line = impl_->pending.substr(0, newline);
            impl_->pending.erase(0, newline + 1);
            impl_->pending_since =
                impl_->pending.empty() ? std::nullopt : std::optional(Clock::now());
            return line;
        }
        if (impl_->pending.size() > max_bytes)
            throw std::length_error("Control frame exceeds byte limit");
        if (!wait_socket(impl_->socket, false, deadline)) {
            if (!impl_->pending.empty())
                throw std::runtime_error("Incomplete control frame timed out");
            return std::nullopt;
        }
        std::array<char, 4096> buffer{};
#ifdef _WIN32
        const int count = ::recv(impl_->socket, buffer.data(), static_cast<int>(buffer.size()), 0);
        if (count < 0 && WSAGetLastError() == WSAEWOULDBLOCK) continue;
#else
        const auto count = ::recv(impl_->socket, buffer.data(), buffer.size(), 0);
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
#endif
        if (count < 0) throw std::runtime_error("Control read failed");
        if (count == 0) {
            shutdown();
            return std::nullopt;
        }
        if (impl_->pending.empty()) impl_->pending_since = Clock::now();
        impl_->pending.append(buffer.data(), static_cast<std::size_t>(count));
    }
    return std::nullopt;
}
void LocalControlChannel::send(std::string_view line, Clock::time_point deadline) {
    std::lock_guard lock(impl_->write_mutex);
    while (!line.empty()) {
        if (closed() || !wait_socket(impl_->socket, true, deadline))
            throw std::runtime_error("Control write unavailable or timed out");
        const auto length = std::min(line.size(), static_cast<std::size_t>(INT_MAX));
#ifdef _WIN32
        const int count = ::send(impl_->socket, line.data(), static_cast<int>(length), 0);
        if (count < 0 && WSAGetLastError() == WSAEWOULDBLOCK) continue;
#else
        const auto count = ::send(impl_->socket, line.data(), length, MSG_NOSIGNAL);
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
#endif
        if (count <= 0) throw std::runtime_error("Control write failed");
        line.remove_prefix(static_cast<std::size_t>(count));
    }
}
std::optional<std::size_t> read_standard_input(std::span<char> bytes, Clock::time_point deadline) {
    if (bytes.empty()) throw std::invalid_argument("Input buffer is empty");
#ifdef _WIN32
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    const auto kind = GetFileType(input);
    if (kind != FILE_TYPE_PIPE && kind != FILE_TYPE_DISK)
        throw std::runtime_error("Interactive host requires pipe or file input");
    while (Clock::now() < deadline) {
        DWORD available = 0;
        if (kind == FILE_TYPE_PIPE) {
            if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE) return 0;
                throw std::runtime_error("Host input pipe failed");
            }
            if (!available) {
                Sleep(1);
                continue;
            }
        }
        DWORD count = 0;
        if (!ReadFile(input, bytes.data(),
                      static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 4096)), &count,
                      nullptr)) {
            if (GetLastError() == ERROR_BROKEN_PIPE || GetLastError() == ERROR_HANDLE_EOF) return 0;
            throw std::runtime_error("Host input read failed");
        }
        return static_cast<std::size_t>(count);
    }
    return std::nullopt;
#else
    const int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags < 0 || fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) < 0)
        throw std::runtime_error("Cannot configure host input");
    while (Clock::now() < deadline) {
        if (!wait_socket(STDIN_FILENO, false, deadline)) return std::nullopt;
        const auto count = ::read(STDIN_FILENO, bytes.data(), bytes.size());
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (count < 0) throw std::runtime_error("Host input read failed");
        return static_cast<std::size_t>(count);
    }
    return std::nullopt;
#endif
}
void close_standard_input() noexcept {
#ifdef _WIN32
    CloseHandle(GetStdHandle(STD_INPUT_HANDLE));
#else
    ::close(STDIN_FILENO);
#endif
}
void write_standard_output(std::string_view bytes, Clock::time_point deadline) {
#ifdef _WIN32
    HANDLE writer = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &writer,
                         THREAD_TERMINATE, FALSE, 0))
        throw std::runtime_error("Cannot own output writer cancellation handle");
    struct HandleOwner {
        HANDLE value;
        ~HandleOwner() { CloseHandle(value); }
    } owned{writer};
    std::mutex mutex;
    std::condition_variable changed;
    bool finished = false;
    // The watchdog is joined before the next write. Cancellation can never
    // target a later operation on the same writer thread.
    std::jthread watchdog([&] {
        std::unique_lock lock(mutex);
        if (!changed.wait_until(lock, deadline, [&] { return finished; })) {
            do {
                CancelSynchronousIo(writer);
            } while (
                !changed.wait_for(lock, std::chrono::milliseconds(10), [&] { return finished; }));
        }
    });
    struct Done {
        std::mutex& mutex;
        std::condition_variable& changed;
        bool& finished;
        ~Done() {
            {
                std::lock_guard lock(mutex);
                finished = true;
            }
            changed.notify_all();
        }
    } done{mutex, changed, finished};
    while (!bytes.empty()) {
        if (Clock::now() >= deadline) throw std::runtime_error("Output write timed out");
        DWORD written = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), bytes.data(),
                       static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 4096)), &written,
                       nullptr) ||
            !written)
            throw std::runtime_error("Output write failed or timed out");
        bytes.remove_prefix(written);
    }
#else
    // This is a dedicated output thread; broken pipe is reported as an I/O
    // failure instead of terminating the host through SIGPIPE.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK, &signals, nullptr) != 0)
        throw std::runtime_error("Cannot contain stdout pipe signals");
    const int flags = fcntl(STDOUT_FILENO, F_GETFL, 0);
    if (flags < 0 || fcntl(STDOUT_FILENO, F_SETFL, flags | O_NONBLOCK) < 0)
        throw std::runtime_error("Cannot configure bounded stdout writes");
    while (!bytes.empty()) {
        if (!wait_socket(STDOUT_FILENO, true, deadline))
            throw std::runtime_error("Output write timed out");
        const auto count =
            ::write(STDOUT_FILENO, bytes.data(), std::min<std::size_t>(bytes.size(), 4096));
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (count <= 0) throw std::runtime_error("Output write failed");
        bytes.remove_prefix(static_cast<std::size_t>(count));
    }
#endif
}
}  // namespace openocean::process
