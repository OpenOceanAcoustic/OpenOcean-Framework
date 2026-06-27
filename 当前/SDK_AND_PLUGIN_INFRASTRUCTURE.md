# SDK And Plugin Infrastructure

SDK Toolchain v1 is a post-M20 plugin infrastructure closure slice, not M21.

## Developer Flow

```text
interface_bind
  -> EditorPluginSpec / PluginSdkPackage
  -> generated manifest / schema / stubs / samples
  -> .apkg directory package
  -> installer plugin store
  -> registry index
  -> HotReloadManager generation
  -> Runner / RunSnapshot / E2E gate
```

## Current Capabilities

- C++ interface_bind declaration path.
- Stable ordered payload schema and editor metadata generation.
- C++ stub, Python Pydantic stub, command executor stub, manifest, schema, sample graph, sample payload generation.
- `.apkg` directory package build and inspect.
- Installer writes plugin store and registry index.
- Duplicate plugin id/version rejection and multi-version coexistence.
- HotReload generation publication.
- Arithmetic smoke path proves package/install facts can reach Runner/RunSnapshot style workflows.

## Boundaries

- SDK does not define universal acoustic payloads.
- SDK-installed plugins must still obey Manifest, Schema, Adapter, Runner, VersionLock, Cache, and RunSnapshot rules.
- Python runtime packaging is not fully promised in v1; Python stub generation is available for developer ergonomics.
