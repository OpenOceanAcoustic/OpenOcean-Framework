#!/usr/bin/env python3
"""Collect reproducible Framework evidence; short mode never certifies production."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import random
import statistics
import subprocess
import sys
import time

PROFILES = {"short": 10, "1h": 3600, "8h": 8 * 3600}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def trace_gate(baseline: list[float], observed: list[float], limit: float) -> dict:
    """Paired block ratios; bootstrap upper 95% CI; unstable clocks do not pass."""
    if len(baseline) != len(observed) or not baseline or any(x <= 0 for x in baseline + observed):
        raise ValueError("positive paired performance measurements required")
    ratios = [value / base - 1 for base, value in zip(baseline, observed)]
    random_source = random.Random(23001)
    estimates = sorted(statistics.median(random_source.choices(ratios, k=len(ratios))) for _ in range(5000))
    upper = estimates[math.ceil(0.95 * len(estimates)) - 1]
    noise = statistics.median(abs(x - statistics.median(baseline)) for x in baseline) / statistics.median(baseline)
    sufficient = len(ratios) >= 30
    stable = noise <= 0.05
    return {"limit": limit, "blocks": len(ratios), "median_overhead": statistics.median(ratios),
            "upper_95_percent_bootstrap": upper, "baseline_relative_mad": noise,
            "sufficient_blocks": sufficient, "stable_baseline": stable,
            "passed": sufficient and stable and upper <= limit,
            "method": "paired block median ratios; seeded nonparametric bootstrap; 5% baseline MAD limit"}


def validate_profile(profile: str, seconds: int | None) -> int:
    expected = PROFILES[profile]
    if seconds is not None and (profile != "short" or not 1 <= seconds <= 60):
        raise ValueError("duration override is permitted only for short mode, from 1 to 60 seconds")
    return expected if seconds is None else seconds


def verify_identity(report: dict, expected_head: str, certification: bool) -> None:
    if report.get("compiled_commit") != expected_head and certification:
        raise ValueError("binary compiled commit does not match the fixed source HEAD; reconfigure and rebuild")
    if certification and report.get("build_configuration") != "Release":
        raise ValueError("production timing evidence requires a Release binary")
    if not report.get("passed"):
        raise ValueError(report.get("error", "acceptance component failed"))


def run(args: argparse.Namespace) -> int:
    seconds = validate_profile(args.profile, args.seconds)
    args.output.mkdir(parents=True, exist_ok=False)
    repo = args.repository.resolve()
    git = lambda *command: subprocess.check_output(["git", "-C", str(repo), *command], text=True).strip()
    head = git("rev-parse", "HEAD")
    dirty = git("status", "--porcelain", "--untracked-files=all")
    production = args.profile != "short"
    worker_identity = json.loads(subprocess.check_output([str(args.worker.resolve()), "--acceptance-identity"], text=True, timeout=10))
    evidence = {"format": "openocean.framework_acceptance.v1", "profile": args.profile,
                "production_closed": False, "certified": False, "head": head, "dirty": dirty,
                "platform": {"system": platform.system(), "release": platform.release(), "machine": platform.machine(),
                             "python": platform.python_version(), "processor": platform.processor(), "cpu_count": os.cpu_count(),
                             "load_average": os.getloadavg() if hasattr(os, "getloadavg") else None},
                "runner_sha256": sha256(args.runner), "worker_identity": worker_identity, "worker_sha256": sha256(args.worker),
                "dependency_lock_sha256": sha256(args.dependency_lock), "required_soak_seconds": seconds,
                "components": [], "started_unix": time.time()}
    (args.output / "dependency.lock.json").write_bytes(args.dependency_lock.read_bytes())
    index = args.output / "evidence.json"

    def save() -> None:
        index.write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")

    def component(name: str, scenario: str, repeats: int, extra: list[str] | None = None, timeout: float = 180) -> dict:
        if sha256(args.runner) != evidence["runner_sha256"] or sha256(args.worker) != evidence["worker_sha256"]:
            raise ValueError("acceptance binaries changed during evidence collection")
        if production and (git("rev-parse", "HEAD") != head or git("status", "--porcelain", "--untracked-files=all")):
            raise ValueError("source changed during certification")
        result_path = args.output / (name + ".json")
        command = [str(args.runner.resolve()), "--root", str(args.output / name), "--output", str(result_path),
                   "--worker", str(args.worker.resolve()), "--scenario", scenario, "--repeats", str(repeats),
                   "--artifact-bytes", str(args.artifact_bytes)] + (extra or [])
        with (args.output / (name + ".log")).open("w", encoding="utf-8") as log:
            completed = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=timeout, check=False)
        report = json.loads(result_path.read_text(encoding="utf-8")) if result_path.exists() else {"error": "no report produced"}
        evidence["components"].append({"name": name, "returncode": completed.returncode, "report": result_path.name,
                                       "sha256": sha256(result_path) if result_path.exists() else None})
        save()
        if completed.returncode:
            raise ValueError(report.get("error", f"{name} exited {completed.returncode}"))
        verify_identity(report, head, production)
        return report

    try:
        if production and worker_identity["compiled_commit"] != head:
            raise ValueError("reference worker compiled commit does not match fixed HEAD")
        if production and dirty:
            raise ValueError("production evidence requires a clean committed source tree")
        evidence["determinism"] = component("determinism", "determinism", 100)
        blocks = 30 if production else args.performance_blocks
        measurements: dict[str, list[float]] = {key: [] for key in ("baseline", "off", "standard")}
        semantic = None
        for block in range(blocks):
            order = list(measurements)
            order = order[block % 3:] + order[:block % 3]
            for mode in order:
                report = component(f"trace-{block}-{mode}", "trace-" + mode, 5)
                if semantic is not None and report["semantic_digest"] != semantic:
                    raise ValueError("trace mode changed workload outputs")
                semantic = report["semantic_digest"]
                measurements[mode].append(statistics.median(report["samples_ns"]))
        evidence["trace"] = {"measurements_ns": measurements,
            "off": trace_gate(measurements["baseline"], measurements["off"], 0.01),
            "standard": trace_gate(measurements["baseline"], measurements["standard"], 0.05)}
        soak = component("soak", "soak", 1, ["--duration-ms", str(seconds * 1000)], timeout=seconds + 180)
        evidence["soak"] = {key: soak[key] for key in ("elapsed_ms", "peak", "completed_batches", "drained")}
        if soak["elapsed_ms"] < seconds * 1000 or not soak["drained"]:
            raise ValueError("soak duration or drain requirement not met")
        if production and (git("rev-parse", "HEAD") != head or git("status", "--porcelain", "--untracked-files=all")):
            raise ValueError("source changed during certification")
        if sha256(args.dependency_lock) != evidence["dependency_lock_sha256"]:
            raise ValueError("dependency lock changed during evidence collection")
        evidence["functional_passed"] = True
        evidence["certified"] = bool(production and evidence["trace"]["off"]["passed"] and evidence["trace"]["standard"]["passed"])
        # This tool covers infrastructure gates, not coverage, SDK, sanitizers, or the other platform.
        evidence["scope"] = "single-platform mixed Engine, deterministic semantics and trace overhead evidence"
        evidence["finished_unix"] = time.time()
        save()
        return 0 if not production or evidence["certified"] else 2
    except (ValueError, OSError, subprocess.SubprocessError, KeyError) as error:
        evidence["error"] = str(error)
        evidence["finished_unix"] = time.time()
        save()
        print(error, file=sys.stderr)
        return 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", choices=PROFILES, required=True)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--worker", type=Path, required=True)
    parser.add_argument("--repository", type=Path, required=True)
    parser.add_argument("--dependency-lock", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--seconds", type=int)
    parser.add_argument("--artifact-bytes", type=int, default=64 * 1024 * 1024)
    parser.add_argument("--performance-blocks", type=int, default=3, help="short mode only; fewer than 30 never passes overhead gates")
    args = parser.parse_args()
    try:
        validate_profile(args.profile, args.seconds)
        if not 1 <= args.performance_blocks <= 100 or not 1 <= args.artifact_bytes <= 128 * 1024 * 1024:
            parser.error("performance blocks or artifact size outside bounds")
        return run(args)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
