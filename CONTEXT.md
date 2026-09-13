# OpenOcean Framework current context

## Product and rules

Product: `0.0.2-alpha.1`. Generic Blueprint-style simulation framework; underwater
acoustics belongs to independent plugin repositories. Durable rules:
[AGENTS.md](AGENTS.md). Accepted requirements and dependency-based work packages:
[0.0.2 closure](docs/framework/当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/INFRASTRUCTURE_002.md).

Authoring assets -> locked dependency closure -> data/control/call validation ->
immutable hierarchical program -> Runner/call frames -> Artifact/State ->
Snapshot/Trace. Instantaneous data dependencies are acyclic; control loops are
explicit and bounded; nested calls are reusable but never recursive.

## Module graph and independent work

`cpp/modules/modules.json` indexes 12 explicit libraries: Foundation, Contracts,
Identity, Storage, Observability, Project, Compiler, Process, Runtime, Plugin
Package, Plugin Execution, Application. `openocean_core` aggregates their objects.
Each `module.json` owns its sources, public headers, tests and test dependencies.
Compiler depends on asset contracts; Runtime depends on execution contracts.
SDK runtime examples and certification implementation are Application-owned.
Source directories retain historical namespaces; manifests determine ownership.

Configure rejects missing/unowned sources and cyclic/non-topological module
references. `scripts/quality_gates/check_modules.py` additionally checks every
public include, test ownership and private-boundary access. `--changed <paths>`
emits affected module/test sets. Module targets are independently link-tested;
Service and Studio continue to build independently through REST/OpenAPI.

## Current contracts and capabilities

| Area | Current fact | Production status |
|---|---|---|
| Product | 0.0.2-alpha.1 | Candidate under implementation |
| REST / AppHost / stable ABI | v1; REST preserves package_execution_kind | Linux real producer/HTTP tests passed |
| Package spec | v2; immutable nested package closure | Further nested editing/release checks pending |
| Worker | ordinary v3; simulation v4 | Linux verified; Windows code awaits execution |
| Identity | openocean.semantic_identity.v2; endpoint schema revisions included | New cache identity; old checkpoint rejection required |
| Checkpoint | Hybrid v4; Language v1; exact program identity and owned frame data | Nested restart and concurrent ownership regressions passed |
| Shared Artifact | openocean.shared.v2; 64-byte checked header; Windows mapping + Linux shm_open/mmap | Global ledger charges OS pages; Windows execution pending |
| Run resources | maximum 4 runs, 8 managed workers, 512 MiB shared mappings | Linux admission/cancellation tests passed |
| Nested execution | Mixed DAG/Hybrid explicit continuations; independent call interpreters; instance locks | Runner restart and no-side-effect-replay regression passed |
| Nested UI | Recursive immutable inspection, derive, schema loading, revisioned parent-reference update | Real backend browser 2/2 development cases passed |

Process pools, Command and Python share worker permits; idle workers are charged
and can be reclaimed by their owner for another waiting run. Linux process groups
and Windows pre-resume Job assignment own descendant cleanup. Simulation and
ordinary worker waits receive cancellation. Blocking plugin tasks use the I/O pool.
One engine computation pool is shared; finishing one run cannot shut it down.
These guarantees provide fault containment, not hostile-code OS sandboxing.

## Work status and evidence

Integration branch: `feat/framework-0.0.2`; integrated behavior checkpoint:
`2272125`. Baseline: `f5709ce` (CTest 88/96, Service 39/43, Studio 55/55).

| Package | Owner role | State / next dependency |
|---|---|---|
| G0 | Integration | Integrated; shared interface changes coordinated explicitly |
| W1 | Foundation / Integration | Integrated module graph and identity; strict value parsing and cleanup repair in progress |
| W2 | Process | Integrated shared permits, protocol exception containment, Linux process cleanup; Windows evidence pending |
| W3 | Artifact | Integrated physical mapping ledger, checked header and nested producer identity; platform certification pending |
| W4 | Compiler | Integrated path availability, Sequence, reference model, strict graph parsing and transactional edit validation |
| W5 | Runtime / Observability | Integrated mixed continuations, owned state/checkpoints, nested Snapshot sources and acknowledged cancellation |
| W6 | SDK / Project | Integrated immutable dependency closure, journal-backed assets and explicit revisioned parent-reference update |
| W7 | Service / Studio | Integrated backend validation and nested editor; real browser development cases passed |
| W8 | Verification / Distribution | Implementing strict coverage gates, native platforms, acceptance workloads and external plugin certification |

Per-package records are under the linked closure's `work-packages/`. A commit
reference identifies implementation, not certification. Current component evidence
in `/mnt/repo/ly/OOA_Framework/audits/`:

- `cancel-acknowledgement-tests.log`: Engine and Language full targets passed,
  including active-worker exception cancellation and paused checkpoint abandonment.
- `service-strict-graph-tests.log`: 49/49 real AppHost/Service tests passed.
- `studio-contracts-latest-tests.log`: 66/66 tests; corresponding Vite build passed.
- `w8-observe-real-browser.log`: 2/2 real nested browser cases; Snapshot records
  retain six nodes, three frames and four locked packages.
- `ctest-002-fifth.log`: 98/99 native targets passed; the remaining golden expected
  32 attributes instead of the new 33. Corrected and checked by
  `project-golden-latest-tests.log`. A fresh 101-target root suite is running.
- Acceptance tools now exercise one Engine with four overlapping nested runs,
  post-Artifact failure/crash, active cancellation, persisted pause/resume and
  shared-memory pressure. A short development preflight at tool commit `6a193a3`
  passed 100 deterministic repeats and resource drain. Its three-block Debug Trace
  measurements are not certification; standard overhead exceeded 5%.

## Commands and remaining production gates

Root: `cmake --preset gcc-debug`, `cmake --build --preset gcc-debug`,
`ctest --preset gcc-debug`. Install matching yaml-cpp/libarchive explicitly; no
implicit downloads. Service integration must set OPENOCEAN_APP_HOST,
OPENOCEAN_PLUGIN_BUILDER, OPENOCEAN_MOCK_WORKER and OPENOCEAN_COMMAND_MOCK_TOOL to
this build. Studio: `npm --prefix studio test`, `npm --prefix studio run build`.
Use separate worktrees, builds, runtime stores and ports for each work package.

**Production Closed: false.** Remaining evidence: final-candidate native and real
browser suites, broader property/fuzz cases and minimization, Windows UCRT/MSVC/
clang-cl, Linux sanitizers, generated line/branch coverage, external SDK consumers,
precisely locked real domain plugin, Release Trace thresholds, and continuous mixed
soaks. Recollect affected evidence after final behavior changes.

| Continuous soak gate | Current disposition |
|---|---|
| Linux 1 hour / 8 hours | Required; pending a frozen validated Release candidate |
| Windows 1 hour | Required; pending platform build and validation |
| Windows 8 hours | **User deferred on 2026-09-13 (用户暂缓)**; do not run or request a host now; not passed |

Other gates are not waived by the Windows 8-hour deferral. No short run, historical
result or generated fixture substitutes for required production evidence.

## Active verification gaps

- Latest pushed CI candidate `6491766` predates the subsequent cancellation,
  Tensor alignment, Snapshot and defensive parsing fixes. Its results cannot certify
  the current source. Formatting/static analysis debt and coverage thresholds are
  still being repaired and measured. GCC coverage uses atomic counters, initial
  unexecuted-line capture and branch-preserving LCOV processing.
- The locked external Bellhop plugin `3fb89a2` is accessible and its commit/tree
  checks pass, but it expects a separately supplied model worker. Newer plugin
  `b187738` has a source-linked model submodule fixed to
  `7e2b8a099804f1702e119d8fca8bc1c976e062bc`; fetching that exact model commit fails
  with `not our ref`. The product lock is unchanged. Neither source checkout alone
  nor a substituted model revision certifies real Bellhop execution.
- Local full Release build exposed a GCC 15 optimized deque-to-vector diagnostic;
  `fa7a03a` constructs ledger samples explicitly. Build validation is in progress.
