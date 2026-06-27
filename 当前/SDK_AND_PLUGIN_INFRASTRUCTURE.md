# SDK And Plugin Infrastructure

Date: 2026-06-27

SDK Toolchain v1 is a post-M20 plugin infrastructure closure slice, not M21. It exists to let plugin developers declare plugin interfaces, generate package metadata and stubs, build `.apkg` packages, and install them into an OpenOcean plugin store.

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

## Code Fact Baseline

Main header:

```text
cpp/include/openocean/plugin/sdk.hpp
```

Main implementation:

```text
cpp/src/plugin/sdk.cpp
```

Tool entry:

```text
cpp/tools/openocean_plugin_builder/main.cpp
```

Tests:

```text
cpp/tests/unit/plugin/test_sdk_toolchain.cpp
cpp/tests/unit/plugin/test_plugin_sdk.cpp
```

Key public types:

| Type | Purpose |
| --- | --- |
| `plugin::InterfaceBindBuilder` | Explicit C++ declaration surface, similar in spirit to interface binding. |
| `plugin::PluginSdkPackage` | Generated plugin SDK package facts. |
| `plugin::GeneratedFile` | Stable generated file abstraction. |
| `plugin::ApkgPackage` | v1 directory-package `.apkg` representation. |
| `plugin::PluginInstallOptions` | Installer options, including plugin store root and hot reload manager. |
| `plugin::InstalledPluginPackage` | Installed plugin fact with generation. |
| `plugin::SdkPayloadBuilder` | Payload schema/editor field builder. |
| `plugin::SdkNodeBuilder` | Node metadata builder. |
| `plugin::PluginSdkBuilder` | Editor plugin spec builder. |

## Current Capabilities

- C++ `interface_bind` declaration path.
- Stable ordered payload schema and editor metadata generation.
- C++ SDK stub, Python Pydantic stub, command executor stub generation.
- Manifest, schema, sample graph, sample payload generation.
- `.apkg` v1 directory package build and inspect.
- Installer writes plugin store and registry index.
- Duplicate plugin id/version rejection and multi-version coexistence.
- HotReload generation publication.
- Arithmetic smoke package proves SDK package/install facts can reach Runner/RunSnapshot-style workflows.

## `.apkg` v1 Boundary

v1 `.apkg` is a directory package, not a zip single file. This is deliberate:

- avoids extra zip/miniz dependency;
- makes tests deterministic;
- lets installer depend on package root semantics;
- leaves room to replace the container later without changing the manifest/schema contract.

## Relationship To M00-M20

| Module | Relationship |
| --- | --- |
| M02 | SDK generates plugin manifest facts. |
| M13 | SDK preserves plugin-owned payload schema; it does not define universal physical payload. |
| M15 | SDK extends editor metadata and artifact descriptor foundations. |
| M17 | Installed plugins must run through Runner. |
| M19 | Installer must publish generation/version facts. |
| M20 | SDK packages require E2E regression before production runtime use. |

## Boundaries

- SDK does not define universal acoustic payloads.
- SDK-installed plugins must still obey Manifest, Schema, Adapter, Runner, VersionLock, Cache, and RunSnapshot rules.
- Python runtime packaging is not fully promised in v1; Python stub generation is available for developer ergonomics.
- v1 does not make dynamic third-party code safe by itself. Process isolation and Runner governance remain required.

## Acceptance

SDK-related changes must verify:

- invalid plugin id/version/schema/field names fail with diagnostics;
- generated field order is stable across schema, editor metadata and samples;
- malicious paths such as `../evil` are rejected;
- missing manifest, digest mismatch, version conflict and invalid schema fail;
- same plugin id/version duplicate install is rejected by default;
- different versions can coexist;
- install publishes a new hot reload generation;
- arithmetic example remains a smoke path.
