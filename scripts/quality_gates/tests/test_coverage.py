"""Coverage gates reject missing producers, moved-code evasions and bad LCOV."""
import contextlib
import copy
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location("check_coverage", Path(__file__).parents[1] / "check_coverage.py")
checker = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = checker
SPEC.loader.exec_module(checker)


def record(path, lines, branches=None):
    branches = branches or {}
    result = [f"SF:{path}"]
    result += [f"DA:{line},{hits}" for line, hits in lines.items()]
    result += [f"BRDA:{line},{block},{branch},{hits}" for (line, block, branch), hits in branches.items()]
    result += [f"LF:{len(lines)}", f"LH:{sum(n > 0 for n in lines.values())}",
               f"BRF:{len(branches)}", f"BRH:{sum(n != '-' and int(n) > 0 for n in branches.values())}",
               "end_of_record"]
    return "\n".join(result) + "\n"


class LcovTests(unittest.TestCase):
    def test_exception_blocks_remain_distinct_and_counted(self):
        data = record("a.cpp", {1: 2}, {(1, "e10", 0): "-", (1, "10", 0): 2})
        coverage = checker.parse_lcov(data)["a.cpp"]
        self.assertEqual(coverage.branches, {(1, "e10", "0"): 0, (1, "10", "0"): 2})
        for invalid in ("e", "ee10", "e-1", "x10"):
            with self.subTest(block=invalid), self.assertRaises(checker.CoverageError):
                checker.parse_lcov(data.replace("e10", invalid))

    def test_initial_and_executed_records_merge(self):
        data = record("a.cpp", {1: 0, 2: 0}, {(1, 0, 0): "-"})
        data += record("a.cpp", {1: 2, 2: 0}, {(1, 0, 0): 1})
        coverage = checker.parse_lcov(data)["a.cpp"]
        self.assertEqual(coverage.lines, {1: 2, 2: 0})
        self.assertEqual(coverage.branches, {(1, "0", "0"): 1})

    def test_bad_records_never_pass(self):
        valid = record("a.cpp", {1: 0}, {(1, 0, 0): "-"})
        cases = ["", valid.replace("end_of_record\n", ""),
                 valid.replace("DA:1,0", "DA:1,-1"), valid.replace("DA:1,0", "DA:0,0"),
                 valid.replace("DA:1,0", "DA:1,0\nDA:1,0"),
                 valid.replace("BRF:1\n", ""), valid.replace("LF:1", "LF:2"),
                 valid.replace("BRDA:1,0,0,-", "BRDA:1,0,0,-2"),
                 valid.replace("SF:a.cpp", "SF:a.cpp\nSF:b.cpp"),
                 valid.replace("DA:1,0", "WHATEVER:1"), "DA:1,1\n", "end_of_record\n"]
        for data in cases:
            with self.subTest(data=data):
                with self.assertRaises(checker.CoverageError):
                    checker.parse_lcov(data)

    def test_thresholds_use_exact_integer_ratios(self):
        self.assertTrue(checker.metric(19, 20, 95)["passed"])
        self.assertFalse(checker.metric(18999, 20000, 95)["passed"])
        self.assertTrue(checker.metric(9, 10, 90)["passed"])
        self.assertFalse(checker.metric(8, 10, 90)["passed"])

    def test_capture_root_mapping_never_guesses_basename(self):
        self.assertEqual(checker.source_path(r"C:\a\repo\cpp\src\a.cpp", "c:/a/repo"), "cpp/src/a.cpp")
        self.assertIsNone(checker.source_path("/elsewhere/cpp/src/a.cpp", "/repo"))
        with self.assertRaises(checker.CoverageError):
            checker.source_path("cpp/../hidden.cpp", "/repo")

    def test_scope_includes_all_module_headers_and_tools(self):
        for path in ["cpp/src/new/a.cpp", "cpp/src/private.hpp", "cpp/include/openocean/x.h", "cpp/tools/new/main.cpp", "cpp/modules/new/foo.cpp", "cpp/src/upper.CPP", "cpp/include/inline.inl"]:
            self.assertTrue(checker.production(path), path)
        for path in ["cpp/tests/test.cpp", "cpp/third-party/foo.cpp", "studio/main.ts"]:
            self.assertFalse(checker.production(path), path)


class GcovrTests(unittest.TestCase):
    def report(self):
        branch = {"count": 0, "fallthrough": False, "throw": True,
                  "source_block_id": 2, "destination_block_id": 3}
        rows = [{"line_number": 4, "function_name": "first", "count": 2, "branches": [branch]},
                {"line_number": 4, "function_name": "second", "count": 0, "branches": [dict(branch, count=1)]},
                {"line_number": 7, "function_name": "never", "count": 0, "branches": []}]
        return {"gcovr/format_version": "0.14", "files": [{"file": "a.cpp", "lines": rows}]}

    def test_physical_lines_merge_but_instantiation_branches_stay_distinct(self):
        data = self.report()
        result = checker.parse_gcovr(json.dumps(data))["a.cpp"]
        self.assertEqual(result.lines, {4: 2, 7: 0})
        self.assertEqual(sorted(result.branches.values()), [0, 1])
        data["files"][0]["lines"].reverse()
        self.assertEqual(checker.parse_gcovr(json.dumps(data))["a.cpp"], result)

    def test_old_gcov_branch_numbers_are_supported(self):
        data = self.report()
        for row in data["files"][0]["lines"]:
            row["branches"] = [{"branchno": 0, "count": 0, "fallthrough": False, "throw": False}]
        self.assertEqual(len(checker.parse_gcovr(json.dumps(data))["a.cpp"].branches), 3)

    def test_exclusions_duplicates_and_invalid_counters_fail(self):
        mutations = [
            lambda d: d.update({"gcovr/format_version": "unknown"}),
            lambda d: d["files"].append(copy.deepcopy(d["files"][0])),
            lambda d: d["files"][0]["lines"].append(copy.deepcopy(d["files"][0]["lines"][0])),
            lambda d: d["files"][0]["lines"][0].update(count=-1),
            lambda d: d["files"][0]["lines"][0].update(count=True),
            lambda d: d["files"][0]["lines"][0].update({"gcovr/excluded": True}),
            lambda d: d["files"][0]["lines"][0]["branches"][0].update({"gcovr/excluded": True}),
            lambda d: d["files"][0]["lines"][0]["branches"][0].update(throw="false"),
            lambda d: d["files"][0]["lines"][0]["branches"][0].update(count=-1),
            lambda d: d["files"][0]["lines"][0]["branches"].append(copy.deepcopy(d["files"][0]["lines"][0]["branches"][0])),
            lambda d: d["files"][0]["lines"][0]["branches"][0].pop("destination_block_id"),
        ]
        for mutate in mutations:
            data = self.report()
            mutate(data)
            with self.subTest(data=data), self.assertRaises(checker.CoverageError):
                checker.parse_gcovr(json.dumps(data))
        for text in ('{}', '[]', 'null', '{"files":[],"files":[]}'):
            with self.subTest(text=text), self.assertRaises(checker.CoverageError):
                checker.parse_gcovr(text)


class GcovrCaptureTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("g++") and shutil.which("gcovr"), "GCC and pinned gcovr required")
    def test_real_capture_keeps_unexecuted_units_and_exception_paths(self):
        with tempfile.TemporaryDirectory(prefix="openocean-coverage-reader-") as temp:
            root = Path(temp)
            (root / "main.cpp").write_text("#include <stdexcept>\nint choose(int n) { if (!n) throw std::runtime_error(\"zero\"); return n; }\nint main() { return choose(1) - 1; }\n")
            (root / "never.cpp").write_text("int never(int n) { if (n) return 1; return 0; }\n")
            def run(*args):
                return subprocess.run(args, cwd=root, capture_output=True, text=True, timeout=60, check=True)
            run("g++", "--coverage", "-O0", "main.cpp", "-o", "probe")
            run("g++", "--coverage", "-O0", "-c", "never.cpp")
            run(str(root / "probe"))
            run("gcovr", "--root", str(root), "--no-markers", "--no-exclude-noncode-lines",
                "--include-internal-functions", "--json", "capture.json", str(root))
            data = checker.parse_gcovr((root / "capture.json").read_text())
            self.assertEqual(set(data), {"main.cpp", "never.cpp"})
            self.assertTrue(data["never.cpp"].lines)
            self.assertFalse(any(data["never.cpp"].lines.values()))
            self.assertTrue(data["never.cpp"].branches)
            self.assertFalse(any(data["never.cpp"].branches.values()))
            self.assertTrue(any(hits for hits in data["main.cpp"].branches.values()))
            self.assertTrue(any(not hits for hits in data["main.cpp"].branches.values()))


class CoverageRepositoryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.run_git("init", "-q")
        self.run_git("config", "user.name", "Coverage Fixture")
        self.run_git("config", "user.email", "fixture@example.invalid")
        self.core = "cpp/src/compiler/code.cpp"
        self.tool = "cpp/tools/driver/main.cpp"
        self.header = "cpp/include/openocean/compiler/api.hpp"
        self.write(self.core, "\n".join(f"int f{i}() {{ return 0; }}" for i in range(10)) + "\n")
        self.write(self.tool, "int main() {\n    return 0;\n}\n")
        self.write(self.header, "#pragma once\nint f0();\n")
        for module in checker.CRITICAL_MODULES:
            self.module(module, [self.core] if module == "compiler" else [],
                        [self.header] if module == "compiler" else [])
        self.commit()
        self.base = self.run_git("rev-parse", "HEAD").strip()
        pin = patch.object(checker, "BASE_COMMIT", self.base)
        pin.start()
        self.addCleanup(pin.stop)
        text = (self.root / self.core).read_text().replace("f0() { return 0; }", "f0() { return 1; }")
        self.write(self.core, text)
        self.commit()
        self.capture = self.root / "coverage.info"

    def run_git(self, *args):
        return subprocess.run(["git", "-C", str(self.root), *args], check=True,
                              capture_output=True, text=True).stdout

    def write(self, path, value):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(value, encoding="utf-8")

    def module(self, name, sources, headers=()):
        self.write(f"cpp/modules/{name}/module.json", json.dumps({"sources": sources, "headers": list(headers)}))

    def commit(self):
        self.run_git("add", "cpp")
        self.run_git("commit", "-qm", "fixture")

    def coverage(self, core_hits=None, branches=None, include_tool=True, path=None):
        text = record(str(self.root / (path or self.core)), core_hits or {i: 1 for i in range(1, 11)}, branches)
        if include_tool:
            text += record(str(self.root / self.tool), {2: 1})
        self.capture.write_text(text, encoding="utf-8")

    def evaluate(self, **kwargs):
        return checker.evaluate(self.root, self.capture, kwargs.pop("base", self.base), **kwargs)

    def test_real_git_diff_and_instrumented_line_coverage_pass(self):
        self.coverage()
        report = self.evaluate()
        self.assertEqual(report["status"], "passed", report["errors"])
        self.assertEqual(report["metrics"]["changed_lines"]["total"], 1)
        self.assertEqual(report["metrics"]["critical_lines"]["total"], 10)
        self.assertIn(self.header, report["uninstrumented_headers"])

    def test_missing_entire_tools_translation_unit_fails(self):
        self.coverage(include_tool=False)
        report = self.evaluate()
        self.assertEqual(report["status"], "failed")
        self.assertIn(self.tool, report["missing_translation_units"])

    def test_unexecuted_initial_record_counts_as_uncovered(self):
        self.coverage(core_hits={i: 0 for i in range(1, 11)})
        report = self.evaluate()
        self.assertEqual(report["metrics"]["changed_lines"]["covered"], 0)
        self.assertEqual(len(report["uncovered"]["critical_lines"]), 10)
        self.assertEqual(report["status"], "failed")

    def test_changed_branches_exact_threshold_and_complete_locations(self):
        branches = {(1, 0, i): 1 if i < 9 else "-" for i in range(10)}
        self.coverage(branches=branches)
        self.assertEqual(self.evaluate()["status"], "passed")
        branches[(1, 0, 8)] = 0
        self.coverage(branches=branches)
        report = self.evaluate()
        self.assertFalse(report["metrics"]["changed_branches"]["passed"])
        self.assertEqual(len(report["uncovered"]["changed_branches"]), 2)

    def test_unchanged_critical_lines_are_still_measured(self):
        hits = {i: 1 if i < 10 else 0 for i in range(1, 11)}
        self.coverage(core_hits=hits)
        self.assertEqual(self.evaluate()["status"], "passed")
        hits[9] = 0
        self.coverage(core_hits=hits)
        report = self.evaluate()
        self.assertTrue(report["metrics"]["changed_lines"]["passed"])
        self.assertFalse(report["metrics"]["critical_lines"]["passed"])

    def test_header_instrumentation_is_included(self):
        self.write(self.header, "#pragma once\ninline int answer() { return 42; }\n")
        self.commit()
        self.coverage()
        with self.capture.open("a") as stream:
            stream.write(record(str(self.root / self.header), {2: 0}))
        report = self.evaluate()
        self.assertIn({"path": self.header, "line": 2}, report["uncovered"]["changed_lines"])
        self.assertEqual(report["status"], "failed")

    def test_rename_cannot_hide_changed_behavior(self):
        moved = "cpp/src/compiler/moved.cpp"
        self.run_git("mv", self.core, moved)
        self.module("compiler", [moved], [self.header])
        self.commit()
        self.coverage(core_hits={i: 0 if i == 1 else 1 for i in range(1, 11)}, path=moved)
        report = self.evaluate()
        self.assertIn({"path": moved, "line": 1}, report["uncovered"]["changed_lines"])
        self.assertEqual(report["status"], "failed")

    def test_pure_move_does_not_hide_full_critical_coverage(self):
        moved = "cpp/src/compiler/moved.cpp"
        self.run_git("mv", self.core, moved)
        self.write(moved, self.run_git("show", f"{self.base}:{self.core}"))
        self.module("compiler", [moved], [self.header])
        self.commit()
        self.coverage(path=moved)
        report = self.evaluate()
        self.assertEqual(report["metrics"]["changed_lines"]["total"], 0)
        self.assertEqual(report["metrics"]["critical_lines"]["total"], 10)

    def test_formatting_is_conservative_not_an_exemption(self):
        self.write(self.core, (self.root / self.core).read_text().replace("return", " return"))
        self.commit()
        self.coverage(core_hits={i: 1 if i == 1 else 0 for i in range(1, 11)})
        report = self.evaluate()
        self.assertEqual(report["metrics"]["changed_lines"]["total"], 10)
        self.assertEqual(report["status"], "failed")

    def test_new_module_source_and_tool_must_not_disappear(self):
        self.write("cpp/src/compiler/new.cpp", "int new_api() { return 7; }\n")
        self.module("compiler", [self.core, "cpp/src/compiler/new.cpp"], [self.header])
        self.write("cpp/tools/another/main.cpp", "int main() { return 0; }\n")
        self.commit()
        self.coverage()
        report = self.evaluate()
        self.assertEqual(set(report["missing_translation_units"]),
                         {"cpp/src/compiler/new.cpp", "cpp/tools/another/main.cpp"})

    def test_missing_invalid_and_wrong_base_fail_closed(self):
        self.coverage()
        for base in [None, "does-not-exist", "HEAD"]:
            with self.subTest(base=base):
                report = self.evaluate(base=base)
                self.assertEqual(report["status"], "failed")
                self.assertTrue(report["errors"])

    def test_dirty_production_tree_is_not_candidate_evidence(self):
        self.coverage()
        self.write(self.core, "int dirty() { return 5; }\n")
        report = self.evaluate()
        self.assertIn("clean production tree", report["errors"][0])

    def test_missing_lcov_and_stale_positions_fail(self):
        self.assertEqual(self.evaluate()["status"], "failed")
        self.coverage(core_hits={999: 1})
        self.assertIn("exceeds candidate", self.evaluate()["errors"][0])

    def test_declarations_and_braces_without_DA_are_not_misses(self):
        self.write(self.tool, "int helper();\nint main()\n{\n    return 0;\n}\n")
        self.commit()
        self.coverage()
        text = record(str(self.root / self.core), {i: 1 for i in range(1, 11)})
        text += record(str(self.root / self.tool), {4: 1})
        self.capture.write_text(text)
        report = self.evaluate()
        self.assertEqual(report["status"], "passed", report["errors"])
        self.assertEqual(report["metrics"]["changed_lines"]["total"], 1)

    def test_baseline_must_be_an_ancestor(self):
        self.coverage()
        self.run_git("checkout", "--orphan", "unrelated")
        self.commit()
        report = self.evaluate()
        self.assertEqual(report["status"], "failed")
        self.assertIn("merge-base", report["errors"][0])

    def test_missing_branch_capture_cannot_masquerade_as_no_branches(self):
        self.coverage()
        text = self.capture.read_text().replace("BRF:0\n", "").replace("BRH:0\n", "")
        self.capture.write_text(text)
        report = self.evaluate()
        self.assertEqual(report["status"], "failed")
        self.assertIn("missing BRF", report["errors"][0])

    def test_source_root_mismatch_cannot_be_ignored_into_success(self):
        self.coverage()
        report = self.evaluate(capture_root="/unrelated")
        self.assertEqual(report["status"], "failed")
        self.assertEqual(len(report["missing_translation_units"]), 2)

    def test_missing_critical_module_manifest_is_fatal(self):
        self.run_git("rm", "cpp/modules/runtime/module.json")
        self.commit()
        self.coverage()
        report = self.evaluate()
        self.assertEqual(report["status"], "failed")
        self.assertIn("missing critical module", report["errors"][0])

    def test_unowned_production_source_is_fatal(self):
        path = "cpp/src/other.cpp"
        self.write(path, "int other() { return 0; }\n")
        self.commit()
        self.coverage()
        with self.capture.open("a") as stream:
            stream.write(record(str(self.root / path), {1: 1}))
        report = self.evaluate()
        self.assertEqual(report["status"], "failed")
        self.assertTrue(any("no module owner" in error for error in report["errors"]))

    def test_malformed_manifest_is_a_structured_failure(self):
        self.write("cpp/modules/compiler/module.json", '{"sources": "not-a-list"}')
        self.commit()
        self.coverage()
        report = self.evaluate()
        self.assertEqual(report["status"], "failed")
        self.assertIn("must be a string list", report["errors"][0])

    def test_cli_emits_failure_json_for_missing_base(self):
        self.coverage()
        output = self.root / "report.json"
        args = ["check_coverage.py", "--repo", str(self.root), "--lcov", str(self.capture), "--report", str(output)]
        with patch.object(sys, "argv", args), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(checker.main(), 1)
        self.assertEqual(json.loads(output.read_text())["status"], "failed")


if __name__ == "__main__":
    unittest.main()
