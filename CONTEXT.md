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

Integration branch: `feat/framework-0.0.2`; last integrated behavior checkpoint:
`3775a1f`. Baseline: `f5709ce` (CTest 88/96, Service 39/43, Studio 55/55).

| Package | Owner role | State / next dependency |
|---|---|---|
| G0 | Integration | Integrated; shared interface changes coordinated explicitly |
| W1 | Integration | Integrated modular libraries, semantic identity and boundary gates |
| W2 | Process owner | Integrated Linux cleanup, shared permits and cancellation; Windows pending |
| W3 | Artifact owner | Integrated Linux mapping and global ledger; transport/persistence certification pending |
| W4 | Compiler owner | Integrated successful-value availability, Sequence and bounded reference model; authoritative transactional edit validator integrated |
| W5 | Runtime owner | Integrated durable mixed continuations and owned state restore; production validation pending |
| W6 | Integration | Integrated exact parent-reference update; revision and connected interface checks |
| W7 | Studio owner | Integrated nested explorer; real backend revealed schema/layout bugs now fixed |
| W8 | SDK / verification owners | Integrated portable native SDK and runtime file closure; sanitizer SDK and platform gates ongoing |

Linux root strict GCC build and **97/97 CTest targets** passed in
`/mnt/repo/ly/OOA_Framework/audits/ctest-002-third.log`.
Real C++ AppHost Service suite **45/45** passed in `service-002-third.log` in the
same audit directory. After I/O scheduling and resource integration, seven relevant
native targets passed in `io-budget-tests.log`. These are implementation-stage
working-tree results, not certification of a final release commit.
Boundary negative tests: `python -m unittest discover -s scripts/quality_gates/tests`.

## Commands and remaining production gates

Root: `cmake --preset gcc-debug`, `cmake --build --preset gcc-debug`,
`ctest --preset gcc-debug`. Install matching yaml-cpp/libarchive explicitly; no
implicit downloads. Service integration must set OPENOCEAN_APP_HOST,
OPENOCEAN_PLUGIN_BUILDER, OPENOCEAN_MOCK_WORKER and OPENOCEAN_COMMAND_MOCK_TOOL to
this build. Studio: `npm --prefix studio test`, `npm --prefix studio run build`.
Use separate worktrees, builds, runtime stores and ports for each work package.

**Production Closed: false.** Remaining required evidence includes final-candidate nested
browser E2E with real backend, broader property/fuzz cases and minimization, Windows UCRT/MSVC/clang-cl,
Linux sanitizers, line/branch coverage, SDK consumption outside the checkout,
precisely locked external plugin, deterministic 100 repeats, trace overhead, and
1h/8h mixed soak on both platforms. No historical result or fixture-only browser
test closes these gates. Recollect affected evidence after final behavior changes.

## Subsequent component evidence

After the original full suite, parent-reference native tests passed (5 targets),
real Service passed 46 tests (`service-parent-tests.log`), Studio passed 66 tests
and Vite build (`studio-derived-metadata-tests.log`, `studio-derived-metadata-build.log`).
Runner/DAG passed both full targets (`dag-runner-nested-tests.log`), including a
new complete pause/snapshot/new-run resume test: the first external effect executes
once, the second only after resume; altered call bindings and program identity fail.
Language ownership restore is independently tested with two concurrent instances,
one failing, without erasing a successful instance or a third instance's state.

These are development observations. Full rebuilt Linux suites and new remote CI
are being collected. The first CI candidate exposed baseline formatting/static
analysis debt, GCC-version warnings, an old timing test and obsolete coverage paths.
GCC warnings, rendezvous concurrency and module coverage capture have been repaired;
formatting/static analysis and final coverage thresholds are not yet certified.
The CI Windows clang-cl driver mismatch has a fix awaiting the new candidate.

SDK native module export and explicit `runtime_files` closure passed external Linux
consumption. A copied SDK/consumer was hidden after APKG installation; the installed
worker still ran from the declared dependency closure. New shared-layout and
sanitizer exports require repeat SDK evidence on the integrated commit.

Latest integration: `d441254` rejects malformed typed edits before project journal
commit or session replacement, rejects unknown socket kinds, and retains nested
call/dependency closure. Real AppHost/Service suite passed **49/49** in
`/mnt/repo/ly/OOA_Framework/audits/service-enum-closure-tests.log`. Typed outcome and
SDK toolchain targets passed in `typed-outcome-integration-tests.log`. New internal
runtime events exposed Snapshot node-count/resume-source failures; these remain
open until the Observability integration is tested. The full suite is not currently
claimed green. Per-package handoffs now live in the linked closure's `work-packages/`.

Remote candidate `1ea7048`: Linux native/Service and UBSAN passed; UCRT SDK staging,
clang-cl build and ASAN have failures under investigation. Coverage tests passed,
but concurrent gcov counters caused invalid branch counts; `3775a1f` enables atomic
GCC counters, awaiting new evidence. Local static analysis reported 187 diagnostics;
its tool-error handling and complete report artifacts are fixed, source repair ongoing.
