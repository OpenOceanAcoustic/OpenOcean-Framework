# M20 E2E Regression Gate Plan

Date: 2026-06-27

## Summary

M20 is the C++ end-to-end regression gate for the blueprint simulation
framework. Its job is to prove that the M00-M19 infrastructure works as one
auditable product path:

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> Runner
  -> DAG Runtime
  -> Cache
  -> RunSnapshot
  -> HTML Report
  -> CLI
```

M20 is not a new acoustic algorithm module, not a React UI milestone, and not a
framework-level universal physical payload contract. Acoustic SL/TL/NL/Receiver
and signal-processing modules remain M20+N domain plugin work.

## Implementation Plan

- Add human-readable E2E graph fixtures under the code repository examples area.
- Add a deterministic golden summary for snapshot/report regression checks.
- Add an M20 E2E test suite that uses the product CLI and Runner-facing path
  instead of calling Runtime through a private second path.
- Validate smoke and full-suite concerns:
  - CLI `validate/run/report` produces snapshot and offline HTML.
  - RunSnapshot round-trip preserves stable semantics.
  - Cache second run records a cache hit.
  - Version lock facts reach snapshot and HTML report.
  - Edge-level declarative mapping reaches cache/snapshot provenance.
  - Schema migration success and missing-path failure remain explicit.
  - Hot reload generation leases isolate old and new generations.
  - Unknown executors and malformed graphs fail with diagnostics.

## Safety Rules

- Tests and fixtures may live under `cpp/tests`, `cpp/examples`, or
  `cpp/testdata`; no temporary test helpers may enter public product headers.
- Golden comparison must normalize volatile facts such as timestamps and cache
  digests while still checking status, node identity, cache hit/miss facts,
  version facts, mapping facts, and diagnostics.
- HTML report checks must verify escaped, local, snapshot-derived content only.
- Core must not add physical unit conversion or acoustic payload unification in
  M20.

## Acceptance

- `cmake --build --preset gcc-debug`
- `ctest --preset gcc-debug --output-on-failure`
- `cmake --build --preset gcc-coverage`
- `ctest --test-dir build/gcc-coverage --output-on-failure`
- `cmake --build --preset gcc-coverage --target coverage`
- `git diff --check`

New M20 logic should keep feature coverage at 95% or higher for the declared
M20 feature matrix, and all declared M20 tests must pass.

## Initial Status

Status: completed.

## Implementation Result

- Added `cpp/examples/e2e/minimal_arithmetic_graph.json` for product CLI smoke.
- Added `cpp/examples/e2e/mapping_pipeline_graph.json` for edge-level
  declarative mapping regression.
- Added `cpp/testdata/golden/m20_minimal_arithmetic_summary.json` as a stable
  RunSnapshot golden summary.
- Added `cpp/tests/unit/e2e/test_m20_e2e_regression_gate.cpp`.
- The M20 gate uses `cli::run` and the product Runner path; it does not add a
  second Runtime entrypoint and does not change public product APIs.

## Verification Result

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug -R test_m20_e2e_regression_gate --output-on-failure`:
  passed.
- `ctest --preset gcc-debug --output-on-failure`: 54/54 passed.
- `cmake --preset gcc-coverage`: passed.
- `cmake --build --preset gcc-coverage`: passed.
- `ctest --test-dir build/gcc-coverage --output-on-failure`: 54/54 passed.
- `cmake --build --preset gcc-coverage --target coverage`: passed; report
  generated under `build/gcc-coverage/coverage_report/` and must not be
  committed.
- Whole-project line coverage remains 81.5% as historical baseline. M20 added
  no product source files, so its declared feature matrix is covered through the
  new E2E tests rather than a new source-file line-coverage slice.

## M20 Feature Matrix

- CLI validate/run/report smoke: covered.
- RunSnapshot stable summary and round-trip reading: covered.
- HTML report escaping and snapshot-derived rendering: covered.
- Cache second-run hit: covered.
- Version lock facts in snapshot/report: covered.
- Edge-level declarative mapping provenance: covered.
- Schema migration success and missing-path failure: covered.
- Restart-safe hot reload generation isolation: covered.
- Unknown executor and malformed graph diagnostics: covered.

Feature coverage for the declared M20 matrix: 9/9, 100%.
