# Framework acceptance evidence

Build `openocean_framework_acceptance` and `openocean_acceptance_worker` with the same configured commit. The worker is an SDK native process package, installed into a new Engine workspace. The workload creates a root workflow calling two independent function assets and a native worker, using the current project journal without first saving a project checkpoint.

Run a development check (the output directory must not exist):

```sh
python scripts/acceptance/run_framework_acceptance.py \
  --profile short --seconds 10 \
  --repository . --dependency-lock distribution/openocean-distribution.lock.json \
  --runner /absolute/build/path/openocean_framework_acceptance \
  --worker /absolute/build/path/openocean_acceptance_worker \
  --output /absolute/evidence/framework-short
```

Use `--profile 1h` or `--profile 8h` for the required durations. Duration overrides are rejected for these profiles. Both require a clean committed repository and Release binaries compiled at exactly that HEAD; reconfigure CMake after the final commit before rebuilding. Use the same command and native binaries on Windows. The tool records operating system, architecture, binary hashes, committed source identity, dependency lock and the generated reference package/asset closure. A changed source tree, binary or dependency lock invalidates the evidence.

**Current scheduling (2026-09-13):** the user deferred the Windows 8-hour soak. Do not launch that profile on Windows or request a host for it until resumed. Record it as deferred, never passed. Linux 1-hour/8-hour and Windows 1-hour evidence remain required.

Each invocation first runs 100 fresh-cache deterministic Engine runs and compares public output digests and the declared sequential event order. Performance measurements then rotate baseline / disabled recorder / standard trace blocks over one identical frozen 64-node nested workload. There are 30 paired blocks for production, five measured executions per block and two discarded warmups per process. Gates use the upper 95% bootstrap bound on median paired overhead, with limits of 1% disabled and 5% standard; a baseline relative MAD over 5% rejects the measurement as noisy. These are measured gates, not an assertion that the current implementation passes. The benchmark excludes worker startup and uses Runner so that it can distinguish an absent recorder from an explicitly disabled recorder.

The soak phase keeps one Engine alive for the full duration. It alternates four overlapping nested runs held at an internal worker breakpoint: a mixed active-worker cancellation / failure-or-crash after Artifact commit / persisted pause-resume / success batch, then a four-worker shared Artifact pressure batch. A fifth run must be rejected. Reference workers publish and read back the shared bytes; per-invocation evidence independently checks arithmetic, Artifact content and worker run identity. Framework snapshots must have one top-level run lifecycle and no committed public outputs after failure or cancellation. Sampled global resources must stay within four runs, eight workers and 512 MiB of shared allocations; final drain must reach zero managed resources. Worker cancellation starts only after a process-side start record exists. Per-run evidence is flushed as JSONL, so a partial failed long run retains observations. Worker evidence is an explicit test side effect and is not claimed to roll back with Framework state.

The short profile is always `certified: false`, even if its functional checks pass. Performance gates with fewer than 30 blocks do not pass. The tool never marks `production_closed`; platform SDK consumers, sanitizers, coverage, browser E2E and the other platform remain separate required gates. The output is infrastructure evidence for one exact build on one platform, not an automatic release approval.
