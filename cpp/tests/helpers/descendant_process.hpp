#pragma once
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

inline int write_delayed_descendant_marker(const std::string& marker) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    std::ofstream(marker) << "descendant survived";
    return 0;
}
inline bool spawn_test_descendant(const std::string& executable, const std::string& marker) {
#ifdef _WIN32
    auto command = "\"" + executable + "\" --tree-descendant \"" + marker + "\"";
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
#else
    (void)executable;
    const auto pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) std::_Exit(write_delayed_descendant_marker(marker));
#endif
    std::ofstream(marker + ".started") << "spawned";
    return true;
}
