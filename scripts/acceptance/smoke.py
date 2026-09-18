#!/usr/bin/env python3
"""Real Engine integration and rejection checks; deliberately not production evidence."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--worker", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="openocean-framework-acceptance-") as temp:
        root = Path(temp)
        for scenario in ("determinism", "mixed", "pressure", "trace-baseline", "trace-off", "trace-standard"):
            started = time.monotonic()
            print(f"Starting {scenario}", flush=True)
            output = root / f"{scenario}.json"
            command = [str(args.runner), "--worker", str(args.worker), "--root", str(root / scenario),
                       "--output", str(output), "--scenario", scenario, "--repeats", "2" if scenario == "determinism" else "1",
                       "--artifact-bytes", "4096"]
            result = subprocess.run(command, capture_output=True, text=True, timeout=120)
            assert result.returncode == 0, f"{scenario}: {result.stdout}\n{result.stderr}\n{output.read_text() if output.exists() else ''}"
            evidence = json.loads(output.read_text())
            assert evidence["passed"] and not evidence["certified"]
            if scenario in ("mixed", "pressure"):
                assert evidence["peak"]["runs"] == 4
                assert evidence["drained"]
                assert evidence["run_count"] == (5 if scenario == "mixed" else 4)
            # A completed evidence root may not be silently reused or overwritten.
            again = subprocess.run(command, capture_output=True, text=True, timeout=10)
            assert again.returncode != 0
            print(f"Passed {scenario} in {time.monotonic() - started:.3f}s", flush=True)
        unknown = subprocess.run([str(args.runner), "--scenario", "made-up"], capture_output=True, timeout=10)
        assert unknown.returncode != 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
