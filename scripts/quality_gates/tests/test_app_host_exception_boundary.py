"""Small compiled regressions for the AppHost task/encoding exception boundary."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


def _run_scheduler_regression(tmp_path: Path) -> None:
    compiler = shutil.which('c++')
    if not compiler:
        raise unittest.SkipTest('A C++20 compiler is required for the isolated transport regression')
    root = Path(__file__).resolve().parents[3]
    source = tmp_path / 'regression.cpp'
    source.write_text(r'''
#include "command_scheduler.hpp"
#include "response_encoding.hpp"
#include <atomic>
#include <cstdlib>
#include <cassert>
using namespace openocean::app_host;
int main() {
    std::set_terminate([] { std::_Exit(77); });
    openocean::resource::PerformancePolicy policy;
    CommandScheduler scheduler(policy);
    std::atomic<int> completed{}, errors{};
    CommandScheduler::Work broken{"same-session", 1, CommandScheduler::Clock::now()+std::chrono::seconds(2),
        [](bool, double) { encode_response(nlohmann::ordered_json{{"message", std::string(1, char(0xff))}}, 1024); }};
    broken.on_failure = [&](std::exception_ptr) { ++errors; };
    assert(scheduler.submit(std::move(broken), false));
    assert(scheduler.submit({"same-session", 1, CommandScheduler::Clock::now()+std::chrono::seconds(2),
        [&](bool, double) { ++completed; }}, false));
    scheduler.drain();
    assert(errors == 1 && completed == 1 && scheduler.failed_tasks() == 1);
    assert(!scheduler.faulted());
    bool limited = false;
    try { encode_response(nlohmann::ordered_json{{"data", std::string(4096, 'x')}}, 128); }
    catch (...) { limited = true; }
    assert(limited);
    assert(encode_response(nlohmann::ordered_json{{"ok", true}}, 11) == "{\"ok\":true}");
    CommandScheduler::Work fatal{"same-session", 1, CommandScheduler::Clock::now()+std::chrono::seconds(2),
        [](bool, double) { throw 1; }};
    fatal.on_failure = [](std::exception_ptr) { throw 2; };
    assert(scheduler.submit(std::move(fatal), false));
    scheduler.drain();
    assert(scheduler.faulted());
    assert(!scheduler.submit({}, false));
}
''')
    binary = tmp_path / 'regression'
    command = [compiler, '-std=c++20', '-pthread', '-I'+str(root/'cpp/include'),
               '-I'+str(root/'cpp/third-party/include'), '-I'+str(root/'cpp/tools/openocean_app_host'),
               str(source), str(root/'cpp/tools/openocean_app_host/command_scheduler.cpp'),
               str(root/'cpp/tools/openocean_app_host/response_encoding.cpp'), '-o', str(binary)]
    subprocess.run(command, check=True, capture_output=True, text=True, timeout=60)
    subprocess.run([str(binary)], check=True, capture_output=True, text=True, timeout=5)


class AppHostExceptionBoundaryTests(unittest.TestCase):
    def test_scheduler_contains_encoding_failure_and_returns_ownership(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            _run_scheduler_regression(Path(temporary_directory))
