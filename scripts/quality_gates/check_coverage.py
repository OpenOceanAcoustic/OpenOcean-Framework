#!/usr/bin/env python3
"""Strict gcovr JSON / LCOV gate for the pinned Framework repair baseline.

Requires all initial (gcno) and executed coverage, including branches and tools.
Changed lines use a conservative text diff; formatting changes are NOT exempted.
Only compiler-instrumented DA/BRDA positions enter percentage denominators.
This cannot prove that uninstantiated templates were instrumented or authenticate
that coverage was captured from the reported commit; the CI capture step owns that.
"""
from __future__ import annotations

import argparse
import difflib
import json
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath

BASE_COMMIT = "f5709ce526e4bbf60a57e85e5e9551e804e237de"
CRITICAL_MODULES = frozenset({"compiler", "runtime", "application", "process", "storage",
                              "identity", "observability", "plugin_execution"})
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx"}
HEADER_SUFFIXES = {".h", ".hh", ".hpp", ".hxx", ".ipp", ".tpp", ".inl", ".inc"}
THRESHOLDS = {"changed_lines": 95, "changed_branches": 90, "critical_lines": 90}


class CoverageError(ValueError):
    pass


@dataclass
class Coverage:
    lines: dict[int, int] = field(default_factory=dict)
    branches: dict[tuple[int, str, str], int] = field(default_factory=dict)

    def merge(self, other: Coverage) -> None:
        for line, count in other.lines.items():
            self.lines[line] = self.lines.get(line, 0) + count
        for branch, count in other.branches.items():
            self.branches[branch] = self.branches.get(branch, 0) + count


def integer(value: str, context: str, positive: bool = False) -> int:
    if not re.fullmatch(r"[0-9]+", value):
        raise CoverageError(f"{context}: expected a nonnegative integer, got {value!r}")
    result = int(value)
    if positive and not result:
        raise CoverageError(f"{context}: source line must be positive")
    return result


def parse_lcov(text: str) -> dict[str, Coverage]:
    """Reject truncated, duplicate, negative and summary-inconsistent records."""
    records: dict[str, Coverage] = {}
    name: str | None = None
    current = Coverage()
    summary: dict[str, int] = {}
    for index, raw in enumerate(text.splitlines(), 1):
        if not raw.strip():
            continue
        context = f"LCOV line {index}"
        if raw == "end_of_record":
            if name is None:
                raise CoverageError(f"{context}: record terminator without SF")
            expected = {"LF": len(current.lines), "LH": sum(v > 0 for v in current.lines.values()),
                        "BRF": len(current.branches),
                        "BRH": sum(v > 0 for v in current.branches.values())}
            for key, value in expected.items():
                if key not in summary:
                    raise CoverageError(f"{context}: {name} missing {key}; initial/branch data is required")
                if summary[key] != value:
                    raise CoverageError(f"{context}: {name} inconsistent {key}: {summary[key]} != {value}")
            records.setdefault(name, Coverage()).merge(current)
            name, current, summary = None, Coverage(), {}
            continue
        if ":" not in raw:
            raise CoverageError(f"{context}: malformed record")
        tag, value = raw.split(":", 1)
        if tag in {"TN", "VER"}:
            continue
        if tag == "SF":
            if name is not None or not value or "\x00" in value:
                raise CoverageError(f"{context}: invalid or nested SF")
            name = value
            continue
        if name is None:
            raise CoverageError(f"{context}: {tag} outside an SF record")
        if tag == "DA":
            parts = value.split(",")
            if len(parts) not in {2, 3}:
                raise CoverageError(f"{context}: malformed DA")
            line = integer(parts[0], context, True)
            count = integer(parts[1], context)
            if line in current.lines:
                raise CoverageError(f"{context}: duplicate DA line {line}")
            current.lines[line] = count
        elif tag == "BRDA":
            parts = value.split(",")
            if len(parts) != 4 or not parts[1] or not parts[2]:
                raise CoverageError(f"{context}: malformed BRDA")
            key = (integer(parts[0], context, True), parts[1], parts[2])
            # LCOV 2.x prefixes exception blocks with 'e'. Keep that tag in
            # the identity and denominator; exception branches are not waived.
            if not re.fullmatch(r"e?[0-9]+", parts[1]):
                raise CoverageError(f"{context}: malformed branch block {parts[1]!r}")
            integer(parts[2], context)
            count = 0 if parts[3] == "-" else integer(parts[3], context)
            if key in current.branches:
                raise CoverageError(f"{context}: duplicate BRDA {key}")
            current.branches[key] = count
        elif tag in {"LF", "LH", "BRF", "BRH"}:
            if tag in summary:
                raise CoverageError(f"{context}: duplicate {tag}")
            summary[tag] = integer(value, context)
        elif tag in {"FNF", "FNH"}:
            integer(value, context)
        elif tag in {"FN", "FNDA"}:
            if "," not in value:
                raise CoverageError(f"{context}: malformed {tag}")
            integer(value.split(",", 1)[0], context)
        else:
            raise CoverageError(f"{context}: unsupported LCOV field {tag!r}")
    if name is not None:
        raise CoverageError(f"LCOV truncated before end_of_record for {name}")
    if not records:
        raise CoverageError("LCOV contains no source records")
    return records


def production(path: str) -> bool:
    parts = PurePosixPath(path).parts
    return (len(parts) >= 3 and parts[0] == "cpp"
            and parts[1] not in {"tests", "third-party"}
            and PurePosixPath(path).suffix.lower() in SOURCE_SUFFIXES | HEADER_SUFFIXES)


def parse_gcovr(text: str) -> dict[str, Coverage]:
    """Read pinned gcovr JSON without its lossy LCOV line-summary conversion.

    Count physical source lines once; retain branches from distinct instantiated
    functions separately. No exception, unexecuted or marked code is excluded.
    """
    def unique_object(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise CoverageError(f"duplicate gcovr JSON key {key!r}")
            result[key] = value
        return result

    def number(value, context, positive=False):
        if type(value) is not int or value < (1 if positive else 0):
            raise CoverageError(f"{context}: invalid counter {value!r}")
        return value

    try:
        data = json.loads(text, object_pairs_hook=unique_object)
        if data["gcovr/format_version"] != "0.14" or not isinstance(data["files"], list):
            raise CoverageError("expected gcovr JSON format 0.14 (gcovr 8.6)")
        result = {}
        for source in data["files"]:
            name = source["file"]
            if not isinstance(name, str) or not name or any(c in name for c in "\r\n\x00") or name in result:
                raise CoverageError("duplicate or invalid gcovr source path")
            coverage = Coverage()
            seen = set()
            if not isinstance(source["lines"], list):
                raise CoverageError(f"{name}: invalid line table")
            for row in source["lines"]:
                if row.get("gcovr/excluded", False):
                    raise CoverageError(f"{name}: excluded line; capture with --no-markers")
                line = number(row["line_number"], name, True)
                count = number(row["count"], name)
                function = row.get("function_name", "")
                if not isinstance(function, str) or (line, function) in seen:
                    raise CoverageError(f"{name}:{line}: duplicate or invalid function line")
                seen.add((line, function))
                coverage.lines[line] = coverage.lines.get(line, 0) + count
                if not isinstance(row["branches"], list):
                    raise CoverageError(f"{name}:{line}: invalid branch table")
                for branch in row["branches"]:
                    if branch.get("gcovr/excluded", False):
                        raise CoverageError(f"{name}:{line}: excluded branch")
                    if "branchno" not in branch and not {"source_block_id", "destination_block_id"} <= branch.keys():
                        raise CoverageError(f"{name}:{line}: branch identity is missing")
                    branch_id = number(branch.get("branchno", 0), name)
                    source_id = number(branch.get("source_block_id", 0), name)
                    target_id = number(branch.get("destination_block_id", 0), name)
                    if type(branch["throw"]) is not bool or type(branch["fallthrough"]) is not bool:
                        raise CoverageError(f"{name}:{line}: invalid branch flags")
                    block = json.dumps([function, source_id, target_id, branch["throw"]], separators=(",", ":"))
                    key = (line, block, str(branch_id))
                    if key in coverage.branches:
                        raise CoverageError(f"{name}:{line}: duplicate branch identity")
                    coverage.branches[key] = number(branch["count"], name)
            result[name] = coverage
        if not result:
            raise CoverageError("gcovr contains no source records")
        return result
    except (KeyError, TypeError, json.JSONDecodeError) as error:
        raise CoverageError(f"invalid gcovr report: {error}") from error


def git(repo: Path, *args: str) -> str:
    result = subprocess.run(["git", "-C", str(repo), *args], capture_output=True)
    if result.returncode:
        raise CoverageError(f"git {' '.join(args)} failed: {result.stderr.decode('utf-8', 'replace').strip()}")
    return result.stdout.decode("utf-8")


def changed_lines(old: str, current: str) -> set[int]:
    result: set[int] = set()
    for kind, _, _, first, last in difflib.SequenceMatcher(
            None, old.splitlines(), current.splitlines(), autojunk=False).get_opcodes():
        if kind in {"insert", "replace"}:
            result.update(range(first + 1, last + 1))
    return result


def source_path(value: str, source_root: str) -> str | None:
    """Require an explicit capture-root mapping; never guess a matching basename."""
    value, root = value.replace("\\", "/"), source_root.replace("\\", "/").rstrip("/")
    windows = bool(re.match(r"^[A-Za-z]:/", root))
    absolute = value.startswith("/") or bool(re.match(r"^[A-Za-z]:/", value))
    if absolute:
        prefix = root + "/"
        left, right = (value.casefold(), prefix.casefold()) if windows else (value, prefix)
        if not left.startswith(right):
            return None
        value = value[len(prefix):]
    parts = PurePosixPath(value).parts
    if ".." in parts or not parts:
        raise CoverageError(f"unsafe LCOV source path {value!r}")
    return PurePosixPath(value).as_posix()


def metric(covered: int, total: int, threshold: int) -> dict:
    return {"covered": covered, "total": total, "required_percent": threshold,
            "percent": round(100 * covered / total, 6) if total else None,
            "passed": covered * 100 >= total * threshold,
            "empty": total == 0}


def evaluate(repo: Path, lcov: Path, base: str | None, head: str = "HEAD",
             capture_root: str | None = None, input_format: str = "lcov") -> dict:
    report = {"format": "openocean.coverage_gate.v1", "status": "failed", "errors": [],
              "thresholds": THRESHOLDS.copy(), "required_base": BASE_COMMIT,
              "critical_modules": sorted(CRITICAL_MODULES), "files": [],
              "uncovered": {"changed_lines": [], "changed_branches": [], "critical_lines": []},
              "missing_translation_units": [], "uninstrumented_headers": [],
              "ignored_records": [], "limitations": [
                  "Text-diff changed lines are conservative: formatting can increase the changed set.",
                  "DA/BRDA describe compiler-instrumented positions; uninstantiated templates cannot be measured here.",
                  "CI must capture every gcno, including unexecuted units, from the reported commit; coverage data does not authenticate its producer."]}
    try:
        if not base:
            raise CoverageError("--base must explicitly name the pinned baseline")
        repo = repo.resolve()
        base_sha = git(repo, "rev-parse", "--verify", f"{base}^{{commit}}").strip()
        head_sha = git(repo, "rev-parse", "--verify", f"{head}^{{commit}}").strip()
        report.update(base=base_sha, head=head_sha)
        if base_sha != BASE_COMMIT:
            raise CoverageError(f"base must resolve to {BASE_COMMIT}, got {base_sha}")
        git(repo, "merge-base", "--is-ancestor", base_sha, head_sha)
        working_head = git(repo, "rev-parse", "HEAD").strip()
        if head_sha != working_head:
            raise CoverageError("requested head must match the checked-out HEAD used for coverage")
        dirty = git(repo, "diff", "--name-only", "-z", "HEAD").split("\0")
        dirty += git(repo, "ls-files", "--others", "--exclude-standard", "-z").split("\0")
        dirty = [p for p in dirty if production(p) or (p.startswith("cpp/modules/") and p.endswith("module.json"))]
        if dirty:
            raise CoverageError(f"coverage requires a clean production tree: {dirty}")
        files = git(repo, "ls-tree", "-r", "--name-only", head_sha).splitlines()
        files_set = set(files)
        sources = sorted(p for p in files if production(p))
        if not sources:
            raise CoverageError("no production source/header files in the candidate")
        owners: dict[str, str] = {}
        modules = set()
        for path in files:
            if not path.startswith("cpp/modules/") or not path.endswith("/module.json"):
                continue
            module = PurePosixPath(path).parent.name
            modules.add(module)
            manifest = json.loads(git(repo, "show", f"{head_sha}:{path}"))
            if not isinstance(manifest, dict):
                raise CoverageError(f"module manifest must be an object: {path}")
            for category in ("sources", "headers"):
                entries = manifest.get(category, [])
                if not isinstance(entries, list) or not all(isinstance(entry, str) for entry in entries):
                    raise CoverageError(f"module {category} must be a string list: {path}")
                for entry in entries:
                    if entry not in files_set or not production(entry):
                        raise CoverageError(f"module production source is missing or unsupported: {entry}")
            for source in manifest.get("sources", []) + manifest.get("headers", []):
                if source in owners:
                    raise CoverageError(f"duplicate module ownership for {source}")
                owners[source] = module
        if not CRITICAL_MODULES <= modules:
            raise CoverageError(f"missing critical module manifests: {sorted(CRITICAL_MODULES - modules)}")
        reader = {"lcov": parse_lcov, "gcovr": parse_gcovr}.get(input_format)
        if reader is None:
            raise CoverageError(f"unknown coverage input format {input_format!r}")
        report["input_format"] = input_format
        raw = reader(lcov.read_text(encoding="utf-8"))
        coverage: dict[str, Coverage] = {}
        for name, record in raw.items():
            path = source_path(name, capture_root or str(repo))
            if path is None or not production(path):
                report["ignored_records"].append(name)
                continue
            if path not in files_set:
                raise CoverageError(f"LCOV production source is absent from candidate: {path}")
            coverage.setdefault(path, Coverage()).merge(record)
        rename_items = git(repo, "diff", "--name-status", "-z", "--find-renames", base_sha, head_sha).split("\0")
        renames: dict[str, str] = {}
        cursor = 0
        while cursor < len(rename_items) and rename_items[cursor]:
            status, old = rename_items[cursor:cursor + 2]
            cursor += 2
            if status.startswith(("R", "C")):
                renames[rename_items[cursor]] = old
                cursor += 1
        base_files = set(git(repo, "ls-tree", "-r", "--name-only", base_sha).splitlines())
        totals = {name: [0, 0] for name in THRESHOLDS}
        for path in sources:
            owner = owners.get(path, "tools" if path.startswith("cpp/tools/") else None)
            if owner is None:
                report["errors"].append(f"production file has no module owner: {path}")
            text = git(repo, "show", f"{head_sha}:{path}")
            old_path = renames.get(path, path)
            old = git(repo, "show", f"{base_sha}:{old_path}") if old_path in base_files else ""
            changed = changed_lines(old, text)
            record = coverage.get(path)
            critical = owner in CRITICAL_MODULES
            if record is None:
                if PurePosixPath(path).suffix.lower() in SOURCE_SUFFIXES:
                    report["missing_translation_units"].append(path)
                else:
                    report["uninstrumented_headers"].append(path)
                report["files"].append({"path": path, "module": owner, "critical": critical,
                                        "changed_text_lines": sorted(changed), "coverage_record": False})
                continue
            max_line = len(text.splitlines())
            positions = set(record.lines) | {key[0] for key in record.branches}
            if any(line > max_line for line in positions):
                raise CoverageError(f"LCOV source location exceeds candidate file length: {path}")
            selected = {line: hits for line, hits in record.lines.items() if line in changed}
            branches = {key: hits for key, hits in record.branches.items() if key[0] in changed}
            values = {"changed_lines": (sum(v > 0 for v in selected.values()), len(selected)),
                      "changed_branches": (sum(v > 0 for v in branches.values()), len(branches)),
                      "critical_lines": (sum(v > 0 for v in record.lines.values()), len(record.lines)) if critical else (0, 0)}
            for name, (hits, count) in values.items():
                totals[name][0] += hits
                totals[name][1] += count
            report["files"].append({"path": path, "module": owner, "critical": critical,
                "old_path": old_path, "changed_text_lines": sorted(changed), "coverage_record": True,
                "metrics": {name: metric(*value, THRESHOLDS[name]) for name, value in values.items()}})
            report["uncovered"]["changed_lines"].extend(
                {"path": path, "line": line} for line, hits in sorted(selected.items()) if not hits)
            report["uncovered"]["changed_branches"].extend(
                {"path": path, "line": key[0], "block": key[1], "branch": key[2]}
                for key, hits in sorted(branches.items()) if not hits)
            if critical:
                report["uncovered"]["critical_lines"].extend(
                    {"path": path, "line": line} for line, hits in sorted(record.lines.items()) if not hits)
        report["metrics"] = {name: metric(*values, THRESHOLDS[name]) for name, values in totals.items()}
        if report["missing_translation_units"]:
            report["errors"].append("initial/executed coverage is missing for production translation units")
        if not totals["critical_lines"][1]:
            report["errors"].append("critical Core chain has no instrumented line coverage")
        for name, values in report["metrics"].items():
            if not values["passed"]:
                report["errors"].append(f"{name} is below its required {THRESHOLDS[name]}%")
        report["status"] = "passed" if not report["errors"] else "failed"
    except (CoverageError, OSError, UnicodeError, json.JSONDecodeError) as error:
        report["errors"].append(str(error))
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path.cwd())
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--lcov", type=Path)
    inputs.add_argument("--gcovr", type=Path)
    parser.add_argument("--base", help=f"must resolve to {BASE_COMMIT}")
    parser.add_argument("--head", default="HEAD")
    parser.add_argument("--source-root", help="exact checkout prefix used by the LCOV capture, for relocated reports")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    report = evaluate(args.repo, args.lcov or args.gcovr, args.base, args.head, args.source_root,
                      "lcov" if args.lcov else "gcovr")
    encoded = json.dumps(report, ensure_ascii=False, indent=2) + "\n"
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(encoded, encoding="utf-8")
    print(encoded, end="")
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(main())
