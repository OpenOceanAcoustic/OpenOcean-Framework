# W3: contract object ports and editor interface binding

Status: Implementing; implementation ready for integration. Tests, browser E2E,
model execution and stress checks are authored/deferred, not executed. This entry
is committed with the W3 implementation; it is not production evidence.

## Implemented facts

- Application templates consume SDK `ManifestPortSpec` identities, versions and
  explicit roles. Named object ports retain their plugin-defined IDs. Internal
  fields remain available for inspection without becoming competing graph pins.
- Existing parameter schemas become `parameter` template descriptors, separate
  from graph data/exec pins. Defaults, enums, ranges and grouping travel through
  AppHost, Service models, generated OpenAPI and Studio to model-option forms.
- Empty object field paths produce edges without field mappings. The existing
  Compiler direct-connection and Runtime per-node/per-pin materialization paths
  handle complete objects; this work adds no execution route or physics code.
- Automatic connection evaluates all sources for each unoccupied target. Unique
  matches are committed together; ambiguity is returned for explicit selection.
  Legacy field matching retains same-path semantics, without first-match guessing.
  Whole objects require exact schema identity/version and the requested role.
- Requests accept expected revision and selected candidates. Already-bound inputs,
  duplicate choices, stale revisions and instantaneous data cycles are rejected.
  The existing Project/session transaction validates and commits the complete patch.
- Registered adapter availability is returned as `adapter_required`, never inserted
  automatically. Missing compatibility remains observable as `incompatible`.
- Studio offers all other plugin nodes as source candidates, supports whole-port
  dragging and ambiguity choices, and uses its asset authoring queue. Retired
  session responses cannot publish graph state or pending connection choices.

## Public views and boundaries

A derived/composed type retains its own identity. An explicitly supplied public
view is an additional typed `output<Base>("public_view", role)` whose projector
produces a real validated Base value. Ordinary object matching then applies.
Class inheritance and structural field similarity never silently grant Base
compatibility. Implicit nested-object projections are not implemented.

This is generic authoring infrastructure, applicable across environment,
propagation and future sonar-chain roles. Physical unit/coordinate constraints
and dynamic model support remain domain/worker validation responsibilities.
The contract-registry/Compiler work package owns dependency locking and dynamic
contract validation. Exact version matching is fail-closed; installing a new
contract package does not retarget an existing graph.

## Static evidence

- C++20 syntax compilation with warnings as errors: templates, connections,
  node creation, bindings, AppHost graph codec/commands and engine regression TU.
- Studio `tsc --noEmit --project studio/tsconfig.json` passes.
- `build/.venv/bin/python scripts/sync_openapi.py` regenerated Service, Studio and
  distribution schema locks; schema generation does not run tests.
- Changed Python implementation files and the new Service regression parse as AST.
- Changed C++ files formatted with clang-format 18.1.8; `git diff --check` clean.

## Deferred regressions and remaining evidence

C++ regression covers declaration reordering, ambiguity, explicit selection,
whole-object edge representation, private-option pin exclusion, revision
conflict, occupancy and cycle rejection. Service regressions cover metadata and
candidate wire-model round-trips plus invalid revision. Studio regression covers
late response from a retired asset session. All are **unrun by user instruction**.
Root integration must supply the full native build/link evidence, full contract
SDK regression integration, real AppHost-to-browser flow, model capability
rejection and later runtime/stress evidence. No Verified/Production Closed claim.

## Packaged Python execution integration

A separate follow-up commit adds `python_runtime_resolver.cpp` owned by Application
and the public `ResolvedPythonRuntime` resolve/targeted-patch API. It inspects the
installed package and checks its registry digest, reads its v3 Python entrypoint,
requires the canonical script to remain inside the installed runtime, and freezes
an interpreter selected by host `OPENOCEAN_PYTHON_EXECUTABLE` or absolute PATH entry.
The existing PythonEnvResolver validates/fingerprints that environment. Package
runtime and optional runtime/python are the explicit import roots; user site and
bytecode writes are disabled. The cache identity includes package digest,
generation, manifest, entrypoint and environment fingerprint.

Both main-graph and compiled-callable preparation register the existing isolated
Python executor by plugin/version/manifest key. Scheduled modes fail, object pin
IDs are retained, and only the requested graph node is patched. A callable reuses
an already installed exact executor without registering the same default manifest
again. Configuration remains RunContext frame-local: no fallback to a main graph
node-ID payload map. Host-approved Artifact roots include persistent artifact
storage and the current run process directory; packages cannot grant roots.

Syntax compilation of the new resolver, prepare_executors and resolver regression
TU passes; authoritative check_modules and run_boundary_check report 12 modules,
zero violations. The historical scripts/check_cpp_boundaries.py still reports
six pre-existing dependencies using obsolete namespace-based rules; it is not the
current module inventory gate. Targeted patch/version/missing-root regressions are
authored and unrun. Full build/link and real package/model execution remain root
integration/later runtime evidence respectively.


## Explicit result presentation follow-up

Runtime recognizes only an explicit `openocean.scalar-grid.v1` output projection:
`x/y {label,unit,values}`, flat y-major `values` and `valid`, and
`value {label,unit,reference}`. It validates finite strictly monotonic axes,
matching shapes and masks, at most 65,536 cells and 8 MiB. Other payloads retain
their existing digest-only representation; no marine names or physical meanings
are inferred. Above-byte-budget outputs are not promoted to previews.

Validated bytes are atomically persisted beside the owning run Snapshot, using
a SHA256 filename. Snapshot outputs carry the content type and an opaque
`openocean-preview://sha256/...` identity. Publication errors propagate to the
existing Snapshot status; no URI is advertised for failed writes. These are
persistent result files, not temporary worker allocations. Returned public
outputs may be presented; private nested frame values are not traversed.

Service's selected-run/output endpoint verifies Snapshot run identity, workspace
containment, derived SHA256 path, byte count and digest before returning bounded
content. It accepts no caller-provided file path and starts no new process.
Studio rejects late responses after run/output changes, labels axes, units,
reference and invalid cells, and renders at most 256 × 256 cells. Larger axes
have an explicit sampled-preview notice and no interpolation claim. Snapshot and
report panels display this view; undeclared/raw results remain ordinary outputs.

C++ syntax compilation of presentation, Snapshot coordination and DAG regression
TU passes. Studio typecheck, OpenAPI regeneration, Python AST parsing and current
12-module ownership/boundary gates pass. New persistence/error, path/digest/run
isolation, bounded-grid and stale-response regressions are authored **not run**.
Full native integration, real browser/model execution and performance remain
outstanding evidence. No runtime stability or production certification claim.


Preview discovery additionally reuses `contracts::parse_contract_json`: a 64-level
nesting limit and duplicate-key rejection apply before format recognition. Parse
failures are ineligible for presentation and retain ordinary output digests, so
arbitrary binary outputs remain supported. No permissive second parse occurs.
Snapshot's preceding Artifact and legacy data-ref discovery also use the same
bounded parser before any Storage decoding, so they cannot bypass this limit.
Deep nesting, duplicate format/nested keys and binary payload regressions were
added and syntax-compiled, not executed.
