"""Tool crashes, stderr diagnostics and missing databases must never pass G2."""
import importlib.util
import subprocess
import sys
from pathlib import Path
from unittest.mock import patch

MODULE = Path(__file__).parents[1] / "run_static_analysis.py"
spec = importlib.util.spec_from_file_location("static_analysis", MODULE)
gate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate)


def fixture_paths(tmp_path):
    cpp = tmp_path / "cpp"
    (cpp / "src").mkdir(parents=True)
    (cpp / "src" / "unit.cpp").write_text("int answer() { return 42; }")
    build = tmp_path / "build"
    build.mkdir()
    (build / "compile_commands.json").write_text("[]")
    return cpp, build


def test_tidy_stderr_and_empty_crash_fail(tmp_path):
    cpp, build = fixture_paths(tmp_path)
    for code, stderr in ((0, "unit.cpp:1: warning: defect"), (9, "")):
        with patch.object(gate, "find_tool", return_value="clang-tidy"), patch.object(
            gate.subprocess, "run", return_value=subprocess.CompletedProcess([], code, "", stderr)
        ):
            status, warnings, rc = gate.run_clang_tidy(cpp, build)
            assert status == "failed" and warnings and rc == 1


def test_available_tidy_without_compile_database_fails(tmp_path):
    cpp, build = fixture_paths(tmp_path)
    (build / "compile_commands.json").unlink()
    with patch.object(gate, "find_tool", return_value="clang-tidy"):
        assert gate.run_clang_tidy(cpp, build)[0] == "failed"


def test_cppcheck_stderr_and_empty_crash_fail(tmp_path):
    cpp, _ = fixture_paths(tmp_path)
    for code, stderr in ((0, "unit.cpp:1: portability: defect"), (9, "")):
        with patch.object(gate, "find_tool", return_value="cppcheck"), patch.object(
            gate.subprocess, "run", return_value=subprocess.CompletedProcess([], code, "", stderr)
        ) as run:
            status, warnings, rc = gate.run_cppcheck(cpp)
            assert status == "failed" and warnings and rc == 1
            assert f"-I{cpp / 'include'}" in run.call_args.args[0]


def test_no_tools_report_is_skipped_not_passed(tmp_path):
    report = tmp_path / "report.json"
    with patch.object(sys, "argv", [str(MODULE), "--report", str(report)]), patch.object(
        gate, "find_tool", return_value=None
    ):
        try:
            gate.main()
        except SystemExit as result:
            assert result.code == 2
        else:
            raise AssertionError("gate did not return its skip status")
    import json
    assert json.loads(report.read_text())["status"] == "skipped"
