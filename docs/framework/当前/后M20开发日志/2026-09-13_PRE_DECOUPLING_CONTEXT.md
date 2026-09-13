# 大文件解耦前的历史状态快照

以下保留基线 c816af0 中 CONTEXT 的历史描述；其中“当前”、测试通过和网络状态均指该历史记录，**不认证本轮重构提交**。最新事实见[根 CONTEXT](../../../../CONTEXT.md)。

# OpenOcean Framework current context

## Product and rules

Product: `0.0.2-alpha.1`. Generic Blueprint-style simulation framework; underwater
acoustics belongs to independent plugin repositories. Durable rules:
[AGENTS.md](../../../../AGENTS.md). Accepted requirements and dependency-based work packages:
[0.0.2 closure](../../../../docs/framework/当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/INFRASTRUCTURE_002.md).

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
`86ee537`. Baseline: `f5709ce` (CTest 88/96, Service 39/43, Studio 55/55).

| Package | Owner role | State / next dependency |
|---|---|---|
| G0 | Integration | Integrated; shared interface changes coordinated explicitly |
| W1 | Foundation / Integration | Integrated module graph, identity, strict Value/ParameterSet parsing, thread-safe units and observable cleanup |
| W2 | Process | Integrated shared permits, protocol exception containment, Linux process cleanup; Windows evidence pending |
| W3 | Artifact | Integrated physical mapping ledger, checked header and nested producer identity; platform certification pending |
| W4 | Compiler | Integrated path availability, Sequence, reference model, strict graph parsing and transactional edit validation |
| W5 | Runtime / Observability | Integrated mixed continuations, owned state/checkpoints, nested Snapshot/Trace sources and acknowledged cancellation |
| W6 | SDK / Project | Integrated immutable dependency closure, journal-backed assets and explicit revisioned parent-reference update |
| W7 | Service / Studio | Integrated backend validation and nested editor; real browser development cases passed |
| W8 | Verification / Distribution | Implementing strict coverage gates, native platforms, acceptance workloads and external plugin certification |

Per-package records are under the linked closure's `work-packages/`. A commit
reference identifies implementation, not certification. Current component evidence
in `/mnt/repo/ly/OOA_Framework/audits/`:

- `cancel-acknowledgement-tests.log`: Engine and Language full targets passed,
  including active-worker exception cancellation and paused checkpoint abandonment.
- `service-current-native.log`: 49/49 real AppHost/Service tests passed after
  the current native rebuild.
- `studio-contracts-latest-tests.log`: 66/66 tests; corresponding Vite build passed.
- `w8-observe-real-browser.log`: 2/2 real nested browser cases; Snapshot records
  retain six nodes, three frames and four locked packages.
- `ctest-recovered-static.log`: 101/101 Debug native targets passed after Foundation,
  cleanup and UnitRegistry repairs. `ctest-release.log`: 101/101 Release targets
  passed after Trace encoding changes. Later edits require affected reruns.
- `ctest-asan-current.log`: 101/101 ASAN targets passed after the Foundation
  and Trace changes at `e962645` (56.33 seconds). The subsequent certification fix also passed its affected ASAN target
  (`ctest-asan-certification.log`, 38.07 seconds).
- `trace-optimization-tests.log`: canonical Trace byte encoding and nested source
  attributes passed with the three affected Trace/Runner targets.
- `format-final.log`: all 354 owned C++ files passed formatting. Module gate:
  12 modules, no ownership/include violations. `quality-model-lock-tests.log`:
  36 Python quality-gate regressions passed, including real nested Git fixtures.
- `raymode-real-browser-3.log`: the real FastAPI/Studio RayMode installation,
  graph editing, SHD export, Snapshot digest, resource drain and deletion flow
  passed. This is separate from the generic nested CoreChain browser cases.
- `raymode-tests.log`: three external plugin tests passed, including real model
  execution and field-layout/invalid-input regressions. `raymode-installed-closure/
  evidence.json`: installed compute-to-SHD execution passed while the build/SDK
  paths were hidden; Snapshot digest and final resource drain were checked.
- `release-trace-optimized/evidence.json`: Release development preflight passed
  100 deterministic repeats and a short mixed soak. Trace-off upper overhead was
  0.258%; standard Trace upper overhead was 36.10% on the persistent filesystem,
  exceeding the 5% gate. Short duration and this failure keep certification false.

## Commands and remaining production gates

Root: `cmake --preset gcc-debug`, `cmake --build --preset gcc-debug`,
`ctest --preset gcc-debug`. Install matching yaml-cpp/libarchive explicitly; no
implicit downloads. Service integration must set OPENOCEAN_APP_HOST,
OPENOCEAN_PLUGIN_BUILDER, OPENOCEAN_MOCK_WORKER and OPENOCEAN_COMMAND_MOCK_TOOL to
this build. Studio: `npm --prefix studio test`, `npm --prefix studio run build`.
Use separate worktrees, builds, runtime stores and ports for each work package.

**Production Closed: false.** Remaining evidence: final-candidate native and real
browser suites, broader property/fuzz cases and minimization, Windows UCRT/MSVC/
clang-cl, Linux sanitizers, generated line/branch coverage, final-platform external SDK/domain plugin
consumers, Release Trace thresholds, clean product packages and continuous mixed
soaks. Recollect affected evidence after final behavior changes.

| Continuous soak gate | Current disposition |
|---|---|
| Linux 1 hour / 8 hours | Required; pending a frozen validated Release candidate |
| Windows 1 hour | Required; pending platform build and validation |
| Windows 8 hours | **User deferred on 2026-09-13 (用户暂缓)**; do not run or request a host now; not passed |

Other gates are not waived by the Windows 8-hour deferral. No short run, historical
result or generated fixture substitutes for required production evidence.

## Active verification gaps

- Latest implementation candidate: `86ee537`. GitHub API requests currently fail with EOF;
  current remote native/Windows results have not been retrieved. Historical CI
  cannot certify this candidate. Windows 8-hour deferral remains narrowly scoped.
- `static-integrated.json` retains the failed full analysis: seven clang-tidy
  move-to-const-reference findings and 133 cppcheck style/performance findings.
  The seven moves have been corrected and the two translation units pass targeted
  clang-tidy; a full final static gate is still required. Owning SDK results must
  not become dangling references merely to satisfy a performance suggestion.
- Coverage collection now succeeds with pinned gcovr 8.6 JSON. At `e962645`,
  `ctest-coverage-final.log` passed 100/100 targets in 231.77 seconds, with no
  missing production translation units. `build/gcc-coverage/coverage-gate.json`
  reports modified-line coverage **75.322137%** (10405/13814), modified-branch
  coverage **39.663805%** (14417/36348), and critical-chain physical-line coverage
  **82.098020%** (20403/24852): all below the required thresholds. Raw
  `coverage.json`, HTML, stage timings and original failed LCOV attempts are
  retained. Exception branches, function instances and historical exclusion
  markers remain counted. Gate/tool regression suite: 41/41 passed, including
  an actual GCC fixture whose never-executed object must have zero-hit coverage.
- The largest uncovered modified-line sets are Engine (407), SDK (352), AppHost
  (345), Language Runtime (139) and DAG Runtime (113). Supplementing AppHost
  producer/Service scenarios and negative execution/asset/SDK cases is the next
  coverage work; formatting relocation is not an exemption.
- Persistent-disk standard Trace overhead remains above the acceptance limit.
  Faster tmpfs measurements do not substitute for the recorded filesystem gate.
- The external model replacement is now implemented, not blocked: distribution
  locks plugin `bd6204e7e63bd6d70c0e980690173910d80d2d4d` (0.2.0) and
  `OpenOceanAcoustic/OpenOcean-Field-RayMode` at
  `4d3cfdf225805579f554716c911b67f72c4b8f17`, including exact Git trees,
  submodule path and repository URL. The plugin feature branch is pushed;
  PR creation has failed with network EOF. Linux real AppHost execution and the full Service/Studio browser flow passed;
  Windows execution and domain numerical certification are not claimed.
- `86ee537` repairs the full plugin certification harness: recovery computation
  uses the resolved worker run budget instead of the 5-second health deadline,
  records that budget, and preserves lease/worker failure diagnostics. The
  slow-recovery and request-id-mismatch regressions pass (`certification-budget-tests.log`).
  Original RayMode full-certification failure is retained. The fixed profile
  passed all 23 checks (`raymode-full-certification-fixed/compute.json`), including
  fault rejection, fresh-worker recovery and final zero resources; writer health
  also passed (`raymode-full-certification/writer.json`). The affected ASAN
  certification target passed. This certifies the tested Linux plugin execution
  contract, not physical accuracy, Windows or full product production closure.
- The coverage artifact remains pinned to `e962645`; `86ee537` changes
  certification behavior and requires recollecting affected coverage before a
  production claim. GitHub PR-body updates and current CI queries still fail
  with network EOF; the review description is prepared in `/tmp/openocean-alpha-pr.md`.
- Distribution assembly currently targets Windows x86_64. Linux SDK consumption
  is verified separately; a clean Linux product bundle remains to be implemented.
