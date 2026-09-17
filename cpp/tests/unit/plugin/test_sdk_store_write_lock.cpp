#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <stdexcept>
#include <utility>

#include "../../../src/plugin/sdk_store_write_lock.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"

#ifndef _WIN32
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#endif

using namespace openocean;
using namespace openocean::plugin;
using sdk_detail::PluginStoreWriteGuard;

TEST_CASE("SDK writer lock excludes independent handles without blocking inspection",
          "[plugin][sdk][store-lock]") {
    resource::ScopedTempDir temporary("openocean-store-lock-");
    const auto root = std::filesystem::path(temporary.path());
    const auto package = root / "package.apkg";
    REQUIRE(build_apkg_package(build_arithmetic_example_plugin_package(), package).ok());
    PluginInstallOptions options;
    options.plugin_store_root = root / "store";
    {
        auto writer = PluginStoreWriteGuard::acquire(options.plugin_store_root);
        REQUIRE(writer.ok());
        auto contender = PluginStoreWriteGuard::acquire(options.plugin_store_root);
        REQUIRE_FALSE(contender.ok());
        REQUIRE(contender.status().code() == ErrorCode::kResourceExhausted);
        REQUIRE(inspect_apkg_package(package).ok());
        auto blocked_install = install_apkg_package(package, options);
        REQUIRE_FALSE(blocked_install.ok());
        REQUIRE(blocked_install.status().code() == ErrorCode::kResourceExhausted);
        auto blocked_uninstall = uninstall_apkg_package("unused", "1", options);
        REQUIRE_FALSE(blocked_uninstall.ok());
        REQUIRE(blocked_uninstall.status().code() == ErrorCode::kResourceExhausted);
        REQUIRE_FALSE(std::filesystem::exists(options.plugin_store_root / "registry.json"));
        // Destruction of a failed contender must not unlock the current owner.
        REQUIRE_FALSE(PluginStoreWriteGuard::acquire(options.plugin_store_root).ok());
    }
    auto installed = install_apkg_package(package, options);
    REQUIRE(installed.ok());
    REQUIRE(uninstall_apkg_package(installed.value().manifest.plugin_id,
                                   installed.value().manifest.version, options)
                .ok());
}

TEST_CASE("SDK writer lock is released after move and exception unwinding",
          "[plugin][sdk][store-lock]") {
    resource::ScopedTempDir temporary("openocean-store-lock-unwind-");
    const auto root = std::filesystem::path(temporary.path());
    bool caught = false;
    try {
        auto acquired = PluginStoreWriteGuard::acquire(root);
        REQUIRE(acquired.ok());
        auto moved = std::move(acquired).value();
        REQUIRE_FALSE(PluginStoreWriteGuard::acquire(root).ok());
        throw std::runtime_error("abort writer transaction");
    } catch (const std::runtime_error&) {
        caught = true;
    }
    REQUIRE(caught);
    REQUIRE(PluginStoreWriteGuard::acquire(root).ok());
}

#ifndef _WIN32
TEST_CASE("SDK writer lock is released by the OS when its process dies",
          "[plugin][sdk][store-lock][linux]") {
    resource::ScopedTempDir temporary("openocean-store-lock-crash-");
    const auto root = std::filesystem::path(temporary.path());
    int ready[2];
    REQUIRE(::pipe(ready) == 0);
    const auto child = ::fork();
    if (child == 0) {
        ::close(ready[0]);
        auto writer = PluginStoreWriteGuard::acquire(root);
        const char result = writer.ok() ? '1' : '0';
        ssize_t written = 0;
        do {
            written = ::write(ready[1], &result, 1);
        } while (written < 0 && errno == EINTR);
        ::close(ready[1]);
        if (!writer.ok() || written != 1) ::_exit(1);
        for (;;) ::pause();
    }
    ::close(ready[1]);
    if (child < 0) ::close(ready[0]);
    REQUIRE(child > 0);
    struct ChildCleanup {
        pid_t process;
        int read_fd;
        ~ChildCleanup() {
            if (process > 0) {
                (void)::kill(process, SIGKILL);
                while (::waitpid(process, nullptr, 0) < 0 && errno == EINTR) {
                }
            }
            ::close(read_fd);
        }
    } cleanup{child, ready[0]};
    pollfd event{ready[0], POLLIN, 0};
    REQUIRE(::poll(&event, 1, 5000) == 1);
    char result = '0';
    REQUIRE(::read(ready[0], &result, 1) == 1);
    REQUIRE(result == '1');
    auto blocked = PluginStoreWriteGuard::acquire(root);
    REQUIRE_FALSE(blocked.ok());
    REQUIRE(blocked.status().code() == ErrorCode::kResourceExhausted);
    REQUIRE(::kill(child, SIGKILL) == 0);
    REQUIRE(::waitpid(child, nullptr, 0) == child);
    cleanup.process = -1;
    REQUIRE(PluginStoreWriteGuard::acquire(root).ok());
}
#endif
