# OpenOcean Framework Agent Contract

This file is the baseline contract for agents working in this repository. It
defines durable project rules: how to read context, how to keep changes scoped,
how to protect public contracts, and how to validate work.

Task-specific instructions belong in the active AI conversation. Treat those
instructions as an additional constraint layer on top of this file.

## Constraint Order

When instructions overlap, follow the most specific applicable rule in this
order:

1. User instructions in the current AI conversation.
2. Task, issue, or work-package requirements from the documentation repository.
3. This `AGENTS.md` baseline contract.
4. Existing code style and local implementation patterns.

Conversation instructions may narrow scope, add temporary quality gates, name
files to avoid, or define a one-off implementation strategy. They should not be
copied into this file unless they are meant to become long-lived project rules.

## External Context

The current companion documentation repository is:

`docs/framework/`

Before changing implementation code, inspect the relevant execution plan,
module work package, design note, or acceptance criteria in that repository.

Useful lookup commands:

```powershell
rg --files docs/framework
rg "CMake|Quality Gate|acceptance|M00|M01|M02|M03|M04|M05|C\+\+" docs/framework
```

If documentation and implementation disagree, do not silently choose one. State
the mismatch, make the smallest justified change, and preserve observable
contracts unless the task explicitly requires a contract change.

## Agent skills

### Issue tracker

Issues and PRDs are tracked in GitHub for this repository. See `docs/agents/issue-tracker.md`.

### Triage labels

Use the default five-role triage label vocabulary. See `docs/agents/triage-labels.md`.

### Domain docs

Use a single-context layout; the companion docs repository is the primary domain and planning source for implementation work. See `docs/agents/domain.md`.

## Repository Boundaries

- `CMakeLists.txt`: root project entry point and root quality-gate anchor.
- `cpp/CMakeLists.txt`: C++ module build graph.
- `cpp/include/openocean`: public C++ API and stable contracts.
- `cpp/src`: C++ implementation details.
- `cpp/tests`: automated and manual C++ validation.
- `cpp/cmake`: CMake options, compiler settings, dependencies, and test setup.
- `cpp/third-party`: vendored dependencies.
- `service/`: FastAPI adapter; no Runtime implementation.
- `studio/`: independently built frontend, consuming REST/OpenAPI.
- `distribution/`: product assembly and real E2E orchestration.
- `docs/framework/`: authoritative architecture, milestone, and acceptance documents.
- `examples`, `scripts`: native examples and repository tooling.

Public contracts belong under `cpp/include/openocean`. Internal implementation
details belong under `cpp/src` or an explicitly internal include location.
Downstream code must not depend on private implementation files.

## Working Rules

1. Read the relevant docs before editing.
2. Inspect existing code before designing new abstractions.
3. Keep changes inside the requested module unless a dependency fix is required.
4. Prefer existing patterns, helpers, and build conventions.
5. Add abstractions only when they remove real complexity or match a local
   pattern.
6. Add or update tests when behavior changes.
7. Keep generated files, build outputs, and unrelated churn out of commits.
8. Report validation performed and remaining risks.

Do not revert user changes or unrelated local work. If unrelated files are
dirty, leave them alone.

## Commit Message Rules

Feature implementation commits must start with the affected milestone module
prefix, such as `M01 feat: add core datatypes` or `M06 fix: propagate
cancellation`. For cross-module feature work, list the affected modules first,
such as `M01/M02 feat: wire schema-backed values`. Use `M00` for scaffold and
quality-gate work, and reserve non-module prefixes such as `docs:` or `chore:`
for changes that do not implement product behavior.

## Contract Protection

The following areas are high-sensitivity contracts. Changes require explicit
task justification and focused tests:

- Public C++ API and ABI boundaries.
- Schema, graph, and node contracts.
- Pin type validation.
- Cache fingerprint, digest, and persistence semantics.
- Runtime execution, scheduling, cancellation, and snapshot semantics.
- Resource ownership, cleanup, and failure behavior.
- Plugin and downstream integration boundaries.

Do not bypass validation to make a failing workflow pass. Fix the caller, the
contract, or the implementation with tests.

## Passive Sonar Equation Spine

OpenOcean's long-term first domain package is a low-code underwater acoustics
workflow system organized around the passive sonar equation. M00-M20 remains a
generic Blueprint-style simulation framework; M20+N brings the passive-sonar
domain back as domain plugin packs, adapters, validators, and examples.

Preserve the existing SDK, CLI, Python Worker, Blueprint Graph, DAG Runtime,
Cache, and RunSnapshot architecture, but treat them as adapters around
interpretable node contracts, not as substitutes for those contracts. The
current domain design source is:

`docs/framework/当前/M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md`

The default domain chain is:

```text
Source / SL
  -> Environment
  -> Propagation / TL
  -> Noise + Reverberation / NL + RL
  -> Receiver + Array + Directivity / DI
  -> Signal Synthesis
  -> Signal Processing / Detection / Classification / Inversion
  -> Result Stream / Artifact / Visualization
```

For passive-sonar semantics, `SL` means source level. A Source may be a passive
target, ship-radiated source, pulse source, continuous source, communication
source, measured replay, or active transmitter. Do not collapse the public
contract to "Transmitter". Source contracts must preserve position, 3D pose,
kinematics, heading or trajectory, radiation/directivity, signal specification,
source-level model, and provenance.

`TL` is not Bellhop and not always an impulse response. Model providers expose
capabilities through `PropagationProduct`: ray models may provide arrivals,
delays, impulse responses, coherent/incoherent pressure, and TL; normal-mode,
wavenumber-integration, and PE models may provide pressure, particle velocity,
transfer functions, and TL; AI providers may provide predicted fields,
inversion outputs, and uncertainty. Signal synthesis must select a method from
declared capabilities and must not assume an impulse response exists.

Do not force all acoustic model outputs into one universal physical data
object. M13 is a Node Contract Interpreter / Validator first: model nodes
declare `DataProductDescriptor`, algorithm nodes declare
`InputRequirementDescriptor`, and Compiler/Runner decide direct match, adapter
suggestion, lossy conversion, or structured refusal. Concrete fields for
ArrivalSet, PressureField, TransferFunction, TLField, AI artifacts, or custom
provider outputs should be refined when the corresponding model or algorithm is
introduced, not guessed globally in advance.

Environment is a first-class shared state, not just SSP plus bathymetry. It must
be able to represent dynamic sea surface, currents, 3D temperature/salinity/depth
data, sound-speed fields, bathymetry or terrain, seabed geoacoustics, boundary
conditions, time variation, data quality, and AI-inversion provenance.

Receiver is the physical receiving platform, array, sensor, pose, motion,
calibration, and directivity layer. `DT` means detector threshold or downstream
detection logic; do not name the receiver module `DT`. Noise and reverberation
are separate first-class NL/RL contracts and should not be hidden inside
PropagationProduct.

Offline files, TCP/UDP streams, replay data, generated simulations, and AI
outputs must enter through declared input modes, adapters, providers, and schema
contracts. `ParameterSet`, metadata maps, Python kwargs, and arbitrary JSON are
allowed only as extension bags for model-private parameters or experimental
fields. They must not carry the main SL/TL/NL/Receiver/Synthesis/Processing
semantics.

Whenever touching M00-M20 code, state which sonar-equation role is affected and
whether the change preserves contract round-trips, capability declarations,
units, coordinates, sampling constraints, diagnostics, cache fingerprints, and
snapshot provenance.

## Payload Schema And Adapter Module Rule

Shared domain contracts and their ready-to-use language types belong to separately
versioned domain libraries. Framework owns descriptor generation, registration,
typed interface binding, exact dependency locking and generic connection analysis;
it must not depend on Field-Core or any domain model. Domain libraries are the
public type authority; legacy model structures connect through explicit bridges.

Generated types, codecs and editor metadata come from one checked descriptor.
Use stable contract identity, never C++ RTTI, Python class names, display labels,
field similarity or inheritance alone to infer compatibility. A derived contract
exports a validated public view as an explicit typed output or adapter. Model
private options are parameter schemas, not implicit data ports.

Prefer typed values, directional port descriptors and domain-specific identifiers
in new internal/developer APIs. Closed choices use enums or tagged variants;
extensible domain roles retain registered identities instead of a framework-wide
marine enum. Parse textual identities at boundaries and preserve their wire
encoding. Use functions for transformations and objects for owned lifecycles;
both authoring styles must converge on the same contracts and managed executor.

Automatic data connections enumerate candidates and commit only unambiguous,
graph-legal choices in one revision-checked edit; report ambiguities and preserve
occupied inputs. Do not infer execution edges. Domain validators remain managed
worker code, and unsupported geometry/products require an explicit adapter or
refusal. Incremental domain additions must not change unrelated generated types,
existing package locks, prepared plans or their identities.

Plugin authors define their own payload schemas for algorithm-specific inputs
and outputs. The plugin editor or SDK may generate typed payload interfaces,
validators, serializers, UI forms, C++ stubs, Python Pydantic models, and test
fixtures from those schemas. Core must not guess or globally standardize every
physical field used by Bellhop, RAM, Kraken, PE, AI providers, waveguide
invariant workflows, Green function workflows, or other niche algorithms.

Runtime-visible payloads must cross node boundaries through `ArtifactRef`
and schema identifiers. Large or private payload contents may be JSON, HDF5,
NPY, MAT, binary, vendor formats, or AI tensor artifacts, but the framework
must at least track schema id/version, media type, URI, digest, size, producer,
plugin version, cache participation, and RunSnapshot provenance.

Connections between plugins should be resolved in this order:

```text
Direct field binding
  -> Declarative mapping
  -> Registered adapter module
  -> Custom adapter module
  -> Structured refusal
```

Field values may come from upstream artifact fields, UI fixed values, graph
parameters, runtime context, or adapter output. Binding and mapping choices
must be compiled into ExecutionPlan, included in cache keys where relevant,
and recorded in RunSnapshot.

YAML is an authoring format only: plugin manifests, human-editable config, and
graph drafts may use YAML when it improves readability. Runtime payloads,
cache fingerprints, RunSnapshot provenance, artifact descriptors, and compiled
ExecutionPlan semantics must continue to use typed structs and JSON semantic
objects. Do not treat YAML text order or YAML-specific syntax as runtime,
cache, or snapshot truth.

Adapters are first-class modules, not hidden code paths. Official, community,
and vendor adapters must use the same `AdapterManifest`, registry, validation,
execution, cache, diagnostic, and RunSnapshot rules. Core must not contain
special-case physical conversion branches such as `if plugin == bellhop`.

## Process Isolation And Pooling Rule

Process-level plugins are the preferred safety boundary for untrusted,
experimental, Python, MATLAB, AI, and external-model code. Do not replace that
boundary with in-process DLL loading, embedded Python, pybind-only execution, or
runtime DLL unload.

`openocean::process::ProcessPoolManager` is an M08/M09 infrastructure backfill
for opt-in persistent workers. It is a performance optimization inside the
process boundary, not a second runtime path. Future Command Runtime, Python
Worker, SDK-installed plugin, or model-provider integration must still enter
through Manifest, Schema, PinType, Adapter, Runner, VersionLock, Cache, and
RunSnapshot.

Pooling must remain generation-aware and defensive:

- Pool keys must include plugin version, ABI version, manifest node id,
  executable identity, cache identity, protocol version, environment
  fingerprint, and M19 generation.
- Worker communication uses an explicitly versioned NDJSON stdio protocol.
  Supported versions and production capabilities are recorded in CONTEXT.md.
- A timeout, request id mismatch, bad JSON, output overflow, reset failure, or
  health failure must destroy the worker and prevent reuse.
- A one-shot process path must remain available as the safest fallback.
- Do not connect the pool to production Runtime paths without a dedicated
  execution plan, focused negative tests, and M20 E2E regression coverage.

## UE5 Blueprint-Style Workflow Intent

OpenOcean should be built toward a UE5 Blueprint-style low-code graph system:
users compose, save, share, replay, debug, and inspect underwater-acoustics
workflows as typed visual graphs. ComfyUI-like dataflow is a useful subset, but
the durable product target is broader: typed pins, data flow, execution flow,
events, control nodes, subgraphs, exposed parameters, graph debugging, and
runtime provenance.

Keep this chain durable:

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> ExecutionEvent / Cache / RunSnapshot
```

UI, CLI, SDK, Python Worker, command plugins, AI providers, offline files, and
real-time streams are adapters into that chain. They must not directly feed
Runtime with UI-private state, arbitrary JSON, kwargs, or giant ParameterSet
payloads. Every executable node must remain traceable through Manifest, Schema,
PinType, Capability, Adapter, provenance, diagnostics, cache keys, and snapshots.

Milestones should still land this incrementally: M06 may execute a DAG-first
ExecutionPlan slice, but its interfaces must leave room for UE5 Blueprint-like
execution pins, events, control flow, breakpoints, node state, and subgraph
execution in later milestones.

## Defensive Programming Gate

Milestone work must default to defensive programming. Public contracts and
user-authored data must validate required IDs, versions, enum strings, duplicate
IDs, dangling references, nullability, ownership assumptions, and malformed
serialization inputs.

Validation failures must be observable through structured diagnostics whenever
the caller, UI, SDK, Compiler, Runtime, or Python Worker can act on the result.
Do not hide invalid state behind permissive defaults, arbitrary JSON, Python
dicts, kwargs, or giant ParameterSet payloads.

For every milestone slice that changes public behavior, add negative tests as
well as happy-path tests. At minimum cover malformed input, missing required
fields or dependencies, serialized round-trip behavior, and diagnostic context.
Completion reports must state which defensive checks and negative tests were
added.

## Coverage And Test Completeness Gate

Implementation work must separate feature coverage, test pass rate, and line
coverage.

- A 95% feature coverage claim requires an explicit feature matrix in the docs
  or final report, with covered and uncovered items named.
- A 100% test claim means every test in the declared gate passed. Failing tests
  must be fixed or reported as blockers; do not relabel partial test results as
  complete.
- Numeric line coverage requires a generated coverage artifact from the active
  toolchain. If no lcov/gcov/genhtml or equivalent report was produced, say that
  line coverage was not generated.
- Public behavior changes in Cache, Runtime, Compiler, Schema, Plugin, SDK,
  Python Worker, and UI areas must include happy-path, negative, round-trip, and
  diagnostic tests.

## Build And Test Gates

Use root-level commands as the default acceptance path:

```powershell
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

For multi-configuration generators such as Visual Studio, pass the built
configuration when running tests:

```powershell
ctest --test-dir build -C Debug --output-on-failure
```

Subdirectory builds may be used for diagnosis, but they do not replace the root
quality gate unless the user explicitly narrows the task.

## C++ Rules

- Use C++20 unless a task explicitly changes the standard.
- Keep MSVC, Clang, and GCC portability in mind where the build supports them.
- Keep source and documentation encoded as UTF-8.
- Fix encoding or mojibake problems before layering logic changes on top.
- Tests should include the headers they use directly.
- Prefer vendored dependencies already present in `cpp/third-party`.
- Do not introduce network dependency fetching into normal configure/build
  paths without explicit approval.

## Review And Reporting

For implementation work, final reports should include:

- What changed.
- Which commands were run.
- Whether configure, build, and tests passed.
- Any tests not run and why.
- Remaining risks or follow-up work.

For review work, report findings first, ordered by severity, with file and line
references where available. Separate confirmed defects from assumptions.

## Updating This Contract

Update this file only for stable rules that should apply to future tasks. Do
not record temporary debugging notes, one-off workarounds, or task-specific
preferences here. Put those in the current AI conversation instead.

When a new durable rule is added, keep it:

- General enough to apply beyond one task.
- Short enough for future agents to actually read.
- Compatible with the existing documentation repository.
- Focused on behavior, boundaries, and validation rather than personal style.

## Monorepo Development Boundary

Core, Service, Studio, Distribution, and current docs share one repository and
one product source commit. Preserve REST and AppHost process boundaries; Studio
must build without compiling C++, and native builds must not require Node.
Service owns `service/contracts/openapi.json`; use `scripts/sync_openapi.py` to
update Studio and release consumers together. External plugins and algorithm
repositories remain separate SDK consumers. Preserve the source history refs
listed in `docs/migration/sources.json`. Historical split documents record past
states; `docs/framework/当前/MONOREPO_MIGRATION.md` defines the current layout.

## Modular Development And Context

Read root CONTEXT.md for the current implementation state, evidence and work
packages. AGENTS.md owns durable constraints; CONTEXT.md owns current facts.
Code proves existing behavior, not that a design requirement has been met.
Conflicts must be recorded as a defect or an explicit design decision.

Work packages progress by declared dependencies, not milestone number:
Planned -> Implementing -> Verified -> Integrated -> Production Closed.
Verified requires component evidence; Integrated requires consumer evidence;
Production Closed requires every mandatory platform and production gate.
Parallel work uses independent branches, worktrees, build directories, runtime
stores and ports. Each module owns its target and tests. The integration owner
maintains aggregate builds, shared contracts, root CONTEXT and release locks.
Keep package progress in its own record to avoid a shared status-file bottleneck.

Every source and public header must have one declared module owner. Dependencies
must be explicit and acyclic; unknown modules and undeclared dependencies fail.
Source relocation and behavior changes should be independently reviewable.
Do not substitute disabled assertions, unsupported-success tests, or mocks for
required production/platform evidence. Field-level wire contracts must be tested
through their real producer and serializer, not just matching schema hashes.

## Workflow, Control And Nested Calls

Treat data dependencies, control flow and plugin calls as distinct typed graphs.
Instantaneous data dependencies are acyclic; feedback requires explicit temporal
state. Control cycles require structured bounded loops. Plugin calls allow deep
composition and repeated/diamond dependencies, but reject direct and indirect
recursion. Do not flatten a composite into an unbounded global graph.

Resolve and lock the complete dependency closure before execution. Runtime only
executes validated plans and call frames, never a mutable authoring graph or an
unlocked newly published plugin version. Structural edit errors roll back the
transaction; incomplete drafts remain saveable but are not executable.

Validate input availability on the actual control path, explicit outcome routes,
loop ownership, scope and return contracts. No implicit fan-out, hidden repair,
zero-filling, swallowed exception or skipped node may turn invalid input into
success. Sequence is ordered; this slice does not introduce parallel Fork/Join.

Invocation locals are frame-scoped. Mutable state is scoped by run, instance path
and state id. Child outputs and framework state publish only at a successful
commit boundary. External side effects cannot be automatically rolled back.
Pause is cooperative; cancellation, event queues, loops, process lifetime and
call depth are bounded. Diagnostics preserve asset, node/pin and nested call path.

Process isolation provides fault containment and owned-resource cleanup, not an
OS permission sandbox against actively escaping malicious code. Engine-wide
budgets must account across runs; run completion cannot clean another run's
resources. Old identity checkpoints fail explicitly, while old snapshots remain
available for read-only reporting.

## Functional Decomposition And State Ownership

Keep public Engine, SDK, Service and API-client facades as composition and
compatibility boundaries. Extract cohesive behavior with narrow private interfaces
and an explicit state owner, not numbered fragments or a universal mutable Context.
Do not include implementation translation units or move them into giant headers.
Bindings and Snapshot coordination belong to Runtime; encoding/storage use their
own modules. Reuse Runner, Project transactions, activation/scheduling and package
services instead of creating alternative execution paths.

Session components own authoring revisions and bindings. Preparation captures
assets and resolves immutable execution identities; execution must not read mutable
authoring registries. Run components own controls, threads and per-run resources;
observation receives immutable copies or read-only handles. Preserve instance and
frame ownership through nested execution, failure, cancellation and recovery.

Registry locks protect reservations, publication and state transitions only.
Perform filesystem operations, process waits, thread joins and callbacks outside
those locks. Use scoped, exception-safe reserve/commit/release transitions across
components. Plugin maintenance excludes active run admission; installation owns
its staging and writer serialization. Cleanup is idempotent, and failed cleanup
retains ownership and observable diagnostics until reconciliation.

Process owns platform handles, tree containment, pipes, deadlines and cancellation;
Python and other execution adapters own specifications and domain serialization.
Pool accounting must not invoke potentially reentrant cleanup callbacks under its
registry lock. Transport limits apply before complete lines are accumulated, and
fault notification cannot depend on capacity in the response queue. Generations
isolate retired process responses; never replay potentially side-effecting commands.

Service domains share one AppHost adapter and state repository. Each Studio asset
session owns its edit queue and revision; observations are scoped by run identity.
Cancel obsolete work or reject stale responses before publication. Revision conflicts
must surface to the author, never silently replay mutations against a newer asset.
Components receive only the capabilities/data they need; backend validation remains
the source of connection and execution legality.

Module and tool manifests own all implementation sources and private headers.
Declare tool dependencies and shared tool headers explicitly; reject unknown owners,
undeclared/private dependencies and cycles even when a tool is disabled. Third-party
implementation libraries belong to their actual consumers and retain those boundaries
in standalone SDK exports. Relocation, interface refactoring and behavior fixes must
remain separately reviewable. File size identifies concentration, not correctness.

Distinguish code inspection, compilation, test execution and production evidence.
When execution is deferred by the user, keep authored regressions and record them
as unrun; never promote a package to Verified using historical results or compilation.

## Structured Values And Identity Boundaries

Internal computations pass contract types or validated JSON objects. Lifecycle
operations use objects with explicit ownership; transformations use typed functions
returning Result/Status. JSON text belongs at protocol/file/legacy DTO boundaries,
not between internal stages. Never accept a mixed object-or-encoded-string value.
Reject simultaneous legacy and structured representations. Keep dynamic extension
objects separate from public domain contracts.

Use the Foundation bounded JSON parser and library-backed YAML conversion. Preserve
quoted strings, reject duplicate keys, invalid numbers, unsupported tags, cycles and
resource overruns; never synthesize success with defaults. Tensor metadata codecs
must not claim to recover numerical contents. Parameter queries own their values
or have an explicit lifetime, never a thread-local temporary.

Use typed identifiers, endpoints and field segments for internal lookup, ownership
and dependency graphs. An object key and an array index are different path segments.
Parse legacy dotted paths and command templates only at compatibility/preparation
boundaries. Log/display spellings and delimiter concatenations are not runtime
identities. Persisted semantic identities use Identity's versioned canonical codec;
raw external package digests retain their specified format.

Maintain audit/structured-interfaces.json when a parser, serialization or composite
key candidate changes. Each active candidate requires an owner, classification,
reason and evidence; exceptions are explicit reviewed boundaries, not a generic
utils escape hatch. The static inventory is not a runtime correctness proof.

## Performance Ownership Rules

Directory descriptions are immutable generation-scoped snapshots; executable integrity is
checked within each run preparation. Keep request correlation independent of waiting,
reserve bounded control capacity, and never replay timed-out mutations automatically.
Read-only polling must not create durable writes. Retire active run objects only after
history publication and owned cleanup; preserve failed publication ownership and admission.
Evict only reconstructible caches, never published results or history references. Immutable
payload references carry their resource lifetime; transport optimizations preserve physical
values, provenance and cancellation/commit boundaries. Performance targets require measured
evidence at the final source and dependency lock, separate from compilation.

### Cancellation, observation and failure ownership

Child activations share their parent's run control and resource budget. Recheck
cancellation at atomic output commit; failed activations must not expose staged
outputs. Owned asynchronous callbacks must finish before captured state is destroyed,
including submission and cache-provider exception paths. Cache failure may fall back
to computation with diagnostics, never manufacture successful output.

Do not hold a session transaction while awaiting a host observation. Publish observations
against the current record; unknown mutation outcomes retain correlation and ownership
until reconciliation, rather than permitting automatic replay. Enforce upload limits
while the multipart library receives bytes, before temporary storage has exceeded the
limit. Cleanup errors preserve the original outcome and the still-owned resource.

### Receipt and observation ownership

A communication failure is not a computation terminal state. Keep last confirmed
business state separate from transport health and reconciliation, retaining admission
and resource ownership for unknown outcomes. Durable command claims bind request
identity, semantic digest and host generation; claimed mutations never replay after
a timeout, disconnect or restart. A submission acknowledgement is not proof that a
run completed. Independent control I/O must remain usable under ordinary output
backpressure. Publish bounded fallback errors without re-encoding the failing value.

### Thread and deletion ownership

A worker handle remains owned across join failure. Do not detach or release admission
as a substitute for successful reclamation. Reaper failures retain diagnostics and
block work whose safe reclamation cannot be guaranteed. Compatibility cleanup must
not delete history, published results or author assets based on age or path labels.
Resource deletion requires authoritative ownership and an exclusive reference check.
