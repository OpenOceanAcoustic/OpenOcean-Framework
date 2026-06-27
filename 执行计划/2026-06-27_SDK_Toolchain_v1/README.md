# SDK Toolchain v1 Implementation Plan

Date: 2026-06-27

## Summary

SDK Toolchain v1 is a post-M20 SDK subsystem closure slice, not a new M21
main milestone. Its purpose is to turn the existing `plugin/sdk` foundation into
a developer-facing plugin toolchain:

```text
interface_bind declaration
  -> EditorPluginSpec / PluginSdkPackage
  -> generated manifest / schema / stubs
  -> .apkg directory package
  -> installer registration
  -> HotReloadManager generation
  -> Runner / RunSnapshot / M20 E2E gate
```

The SDK does not define one universal acoustic physical payload. Plugin authors
still own their payload schemas, adapters, and algorithm-specific semantics.
Core only validates package structure, schema/version facts, generated metadata,
registry installation, cache/snapshot provenance, and safe generation updates.

## Architecture Position

- M02 Plugin Manifest: SDK emits stable plugin manifests and node manifests.
- M13 Payload / Adapter: SDK emits typed payload surfaces from plugin-defined
  schemas; framework-level physical unification remains forbidden.
- M17 Runner: SDK-installed plugins must still execute through Runner-facing
  product paths.
- M19 Version Governance: installed package facts must carry plugin id,
  plugin version, ABI version, schema id/version, package digest, and registry
  generation.
- M20 E2E Regression Gate: SDK gets an E2E path from generated package to
  installed registry and RunSnapshot facts.

## Implementation Slices

### SDK.1 interface_bind

- Add an explicit C++ declaration layer over `PluginSdkBuilder`.
- Developers declare plugin id, name, plugin version, ABI version, payload
  schemas, payload fields, nodes, input/output schema references, runtime
  requirements, and executor kind.
- v1 does not use C++ reflection. Every exported field is declared explicitly.
- The declaration result exports `EditorPluginSpec`, `PluginSdkPackage`, and
  validation diagnostics.

### SDK.2 Generated Artifacts

- Add `GeneratedFile` and generation helpers for:
  - `manifest.json`
  - `schemas/*.json`
  - `editor/*.json`
  - `stubs/cpp/*.hpp`
  - `stubs/python/*.py`
  - `stubs/command/*.json`
  - `samples/graph.json`
  - `samples/input.json`
- Preserve field display order in schema/editor/stub/sample outputs.
- Reject absolute paths, parent-directory traversal, empty paths, NUL bytes,
  duplicate generated paths, and oversized path metadata.

### SDK.3 .apkg Directory Package

- v1 `.apkg` is a deterministic directory package such as
  `openocean.example.arithmetic-0.14.5.apkg/`.
- Required files:
  - `package.json`
  - `manifest.json`
  - `schemas/*.json`
  - `stubs/**`
  - `digests.json`
- `digests.json` records stable content digests for every package file.
- A future single-file zip container may reuse the same manifest and installer
  semantics without changing plugin contracts.

### SDK.4 Installer

- Add installer APIs that validate an `.apkg` package root, copy it into a
  plugin store, write a registry index, and optionally install a restart-safe
  generation into `HotReloadManager`.
- Duplicate `plugin_id + plugin_version` installs are rejected by default.
- Multi-version installs of the same plugin id are allowed.
- Installer never unloads or replaces running code in place.

### SDK.5 E2E Closure

- Add an arithmetic SDK declaration fixture that proves:
  - SDK declaration builds the same product facts as the existing arithmetic
    sample.
  - package generation produces stable `.apkg` contents.
  - installer registers the package into a temp plugin store.
  - generation facts reach HotReloadManager.
  - Runner/DAG arithmetic smoke still produces `1 + 1 = 2`.
  - RunSnapshot provenance can carry SDK/package/version facts.

## Defensive Rules

- No arbitrary kwargs or untyped giant JSON bags may replace declared payload
  schema fields.
- No package file may escape the package root or plugin store root.
- No package install may silently overwrite an existing plugin version.
- No runtime path may bypass Runner, GraphCompiler, or the existing executor
  registry contracts.
- No physical unit conversion or acoustic semantic conversion is introduced in
  SDK Toolchain v1.

## Acceptance

- `cmake --build --preset gcc-debug`
- `ctest --preset gcc-debug -R "plugin_sdk|plugin_installer|sdk" --output-on-failure`
- `ctest --preset gcc-debug --output-on-failure`
- `cmake --build --preset gcc-coverage`
- `ctest --test-dir build/gcc-coverage --output-on-failure`
- `git diff --check`

Feature coverage target: at least 95% of the SDK Toolchain v1 feature matrix.
All newly declared SDK tests must pass 100%.

## Implementation Result

Status: implemented.

- Added `interface_bind` / `InterfaceBindBuilder` as the explicit SDK
  declaration entry over `EditorPluginSpec` and `PluginSdkPackage`.
- Added generated artifact types and validation for manifest, schemas, editor
  payload JSON, C++ stub, Python Pydantic stub, command stub, sample graph, and
  sample payload.
- Added `.apkg` directory package build and inspect APIs with deterministic
  `xxh256` content digests.
- Added installer APIs that install validated packages into a plugin store,
  update `registry.json`, reject duplicate `plugin_id + plugin_version` by
  default, allow multi-version installs, and optionally publish a restart-safe
  `HotReloadManager` generation.
- Added `openocean_plugin_builder` with `arithmetic --output <package.apkg>`
  and `inspect <package.apkg>` smoke commands.
- Added SDK Toolchain tests for declaration, generation, path safety, package
  corruption, duplicate install rejection, multi-version install, hot reload
  generation, and arithmetic runtime smoke.

## Verification Result

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug -R "plugin_sdk|sdk_toolchain" --output-on-failure`:
  2/2 passed.
- Manual `openocean_plugin_builder arithmetic --output ...` and `inspect ...`:
  passed with `D:\MSYS2\ucrt64\bin` on `PATH`.
- `ctest --preset gcc-debug --output-on-failure`: 55/55 passed.
- `cmake --build --preset gcc-coverage`: passed.
- `ctest --test-dir build/gcc-coverage --output-on-failure`: 55/55 passed.
- `cmake --build --preset gcc-coverage --target coverage`: outer command timed
  out after 184 seconds, but lcov/genhtml child processes completed and
  generated `build/gcc-coverage/coverage_report/index.html`.
- LCOV report: line coverage 12132/14961, 81.1%; function coverage 1532/1782,
  86.0%. This is the whole-project historical line-coverage baseline, not the
  SDK feature matrix score.
- `git diff --check` in code and docs repositories: passed, with only CRLF
  normalization warnings.

## SDK Toolchain v1 Feature Matrix

- interface_bind declaration path: covered.
- EditorPluginSpec / PluginSdkPackage export: covered.
- Generated manifest/schema/editor/stub/sample files: covered.
- Ordered payload field output: covered.
- Unsafe generated paths, duplicate paths, and NUL content rejection: covered.
- `.apkg` directory package build and inspect: covered.
- Package digest mismatch rejection: covered.
- Installer plugin store and registry write: covered.
- Duplicate version rejection and multi-version coexistence: covered.
- HotReloadManager generation publication: covered.
- Arithmetic runtime smoke after SDK package/install path: covered.

Feature coverage for declared SDK Toolchain v1 matrix: 11/11, 100%.
