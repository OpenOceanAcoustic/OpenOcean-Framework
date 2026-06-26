# M19 Versioning, Reproducibility, and Safe Reload Plan

Date: 2026-06-27

## Summary

M19 closes the framework-level lifecycle gap for blueprint simulation: plugin version locks, schema migration, cache invalidation, RunSnapshot reproducibility, and restart-safe hot reload. It does not add physical algorithm contracts and does not attempt unsafe in-process DLL unloading.

## Implementation

- Add version compatibility helpers for plugin, ABI, and schema facts.
- Allow plugin manifests with the same `plugin_id` but different `version` to coexist; reject exact duplicate `plugin_id + version`.
- Persist version facts from Blueprint Node into ExecutionPlan Node, then into runtime cache keys and RunSnapshot node attributes.
- Add connection-level schema version facts for strict payload edges.
- Add a developer-registered schema migration registry with explicit `from_version -> to_version` paths.
- Add a generation-based hot reload manager: old acquired generations stay alive for running work, new runs see the latest generation.

## Safety Rules

- Runtime never replaces an executor or plugin instance while a run is active.
- Missing migration paths fail with diagnostics; the framework does not guess physical conversions.
- Cache identity must include plugin version, ABI version, schema version, adapter version, and mapping facts when available.
- RunSnapshot remains the audit source of truth; new version facts are written through attributes to preserve wire compatibility.

## Acceptance

- Version comparison and compatibility tests pass.
- Manifest registry accepts multi-version plugins and rejects exact duplicates.
- Schema migration tests cover success, missing path, invalid registration, exception, and nondeterministic migration.
- Hot reload tests prove generation isolation.
- Existing M16/M17/M18 regression tests continue to pass.
- Full debug and coverage test suites pass before commit.

## Implementation Result

Status: completed.

- Added M19 version compatibility helpers and VersionLock snapshot/cache facts.
- Added multi-version PluginManifestRegistry lookup semantics.
- Added explicit Schema MigrationRegistry with deterministic execution checks.
- Added restart-safe HotReloadManager using generation snapshots.
- Propagated plugin, ABI, adapter, schema, and mapping version facts through Blueprint, ExecutionPlan, Runtime cache, RunSnapshot, and HTML report.
- Preserved the core payload philosophy: no universal acoustic physical field contract and no framework-level physical unit conversion.

## Verification Result

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug --output-on-failure`: 53/53 passed.
- `cmake --build --preset gcc-coverage`: passed.
- `ctest --test-dir build/gcc-coverage --output-on-failure`: 53/53 passed.
- `cmake --build --preset gcc-coverage --target coverage`: passed; HTML remained under `build/gcc-coverage/coverage_report/` and is not committed.
- New M19 source file line coverage: 476/491, 96.95%.
- Whole-project line coverage: 81.5%, kept as historical baseline because earlier modules predate the current coverage gate.

## Deferred by Design

- No in-process DLL unload or executor replacement during a run.
- No automatic physical semantic migration between acoustic algorithms.
- No plugin market or remote discovery in M19.
