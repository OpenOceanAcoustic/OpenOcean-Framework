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
| Hybrid checkpoint | v3 in integrated code | Durable nested stack restart is being implemented |
| Shared Artifact | Windows mapping + Linux shm_open/mmap; shared physical ledger | Linux positive/negative tests passed |
| Run resources | maximum 4 runs, 8 managed workers, 512 MiB shared mappings | Linux admission/cancellation tests passed |
| Nested execution | explicit dataflow frame PCs; shared hybrid state transaction | Hybrid re-entry still synchronous; durable resume pending |
| Nested UI | backend inspection exposes immutable asset_documents | Studio worktree browser verification pending integration |

Process pools, Command and Python share worker permits; idle workers are charged
and can be reclaimed by their owner for another waiting run. Linux process groups
and Windows pre-resume Job assignment own descendant cleanup. Simulation and
ordinary worker waits receive cancellation. Blocking plugin tasks use the I/O pool.
One engine computation pool is shared; finishing one run cannot shut it down.
These guarantees provide fault containment, not hostile-code OS sandboxing.

## Work status and evidence

Integration branch: `feat/framework-0.0.2`; last integrated behavior checkpoint:
`9136e2e`. Baseline: `f5709ce` (CTest 88/96, Service 39/43, Studio 55/55).

| Package | Owner role | State / next dependency |
|---|---|---|
| G0 | Integration | Integrated; shared interface changes coordinated explicitly |
| W1 | Integration | Integrated modular libraries, semantic identity and boundary gates |
| W2 | Process owner | Integrated Linux cleanup, shared permits and cancellation; Windows pending |
| W3 | Artifact owner | Integrated Linux mapping and global ledger; transport/persistence certification pending |
| W4 | Compiler owner | Integrated path availability, loops and dependency traversal; Sequence/reference work ongoing |
| W5 | Runtime owner | Implementing durable nested checkpoint/continuation after frame transaction integration |
| W6 | Integration | Implementing nested asset inspection and explicit parent reference update |
| W7 | Studio owner | Component/browser verified in isolated worktree; awaiting integration |
| W8 | SDK / verification owners | Implementing portable SDK export, reference model and platform gates |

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

**Production Closed: false.** Remaining required evidence includes durable nested
checkpoint restart, explicit parent-reference editing, full nested browser E2E
with real backend, bounded reference/property tests, Windows UCRT/MSVC/clang-cl,
Linux sanitizers, line/branch coverage, SDK consumption outside the checkout,
precisely locked external plugin, deterministic 100 repeats, trace overhead, and
1h/8h mixed soak on both platforms. No historical result or fixture-only browser
test closes these gates. Recollect affected evidence after final behavior changes.
