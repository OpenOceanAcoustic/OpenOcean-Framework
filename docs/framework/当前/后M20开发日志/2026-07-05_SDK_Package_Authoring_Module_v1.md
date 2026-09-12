# SDK Package Authoring Module v1

Status: Implemented, awaiting full regression verification

## Purpose

This slice starts the fourth implementation-order completeness goal:
SDK Package Authoring Module.

The public SDK path remains compact:

```text
interface_bind
  -> build_package
  -> generate_sdk_files / build_apkg_package
  -> install_apkg_package
```

The new work adds a reusable authoring interpretation layer over generated SDK
files. It answers a framework-internal question that used to be scattered
across tests and package inspection code:

```text
Given a PluginSdkPackage and its GeneratedFile set,
what schema/interface/stub/sample/log/runtime facts were authored?
```

## Code Facts

- New module header:
  - `cpp/include/openocean/plugin/sdk_authoring.hpp`
- New module implementation:
  - `cpp/src/plugin/sdk_authoring.cpp`
- Updated SDK toolchain tests:
  - `cpp/tests/unit/plugin/test_sdk_toolchain.cpp`

## New API Surface

- `SdkAuthoringArtifact`
  - records generated file kind, relative path, role, schema id/version,
    interface hash, protocol, digest, and whether the artifact is part of the
    package-required surface.
- `SdkAuthoringIndex`
  - records plugin id/version, stable ABI version, payload encoding, artifacts,
    and validation diagnostics.
- `build_sdk_authoring_index(package, files)`
  - builds the index from an existing `PluginSdkPackage` and generated file
    set.
- `find_authoring_artifact(index, relative_path)`
  - provides a small lookup helper for tests, validators, and future builder
    tooling.

## Design Boundary

This module does not change the plugin developer workflow. It does not add a
new runtime path, does not install packages, does not run plugin workers, and
does not define a water-acoustic physical payload contract.

It is an authoring audit layer for SDK-generated package facts. Builder,
validator, installer, and future Studio developer tools can use it to avoid
re-implementing package fact extraction.

## Defensive Rules

- Existing `validate_generated_files` diagnostics are reused.
- Missing required SDK outputs are reported as authoring diagnostics.
- Interface artifacts must use the current stable ABI and payload encoding.
- Interface artifacts must carry schema and interface hash facts.
- Command/process stub artifacts must be valid JSON objects before protocol
  facts are extracted.
- File digests use the same `openocean.sdk.file.v1` hashing domain as package
  digests.

## Acceptance

Executed verification:

```powershell
cmake --build --preset gcc-debug --target test_sdk_toolchain
ctest --preset gcc-debug -R test_sdk_toolchain --output-on-failure
```

Observed result:

- `test_sdk_toolchain` builds.
- `test_sdk_toolchain` passes.
- New authoring tests cover a valid process-worker package and a missing
  required interface artifact.

## Follow-ups

- Move more SDK generation subroutines behind authoring helpers if `sdk.cpp`
  continues to grow.
- Let `openocean_apkg_validator` consume `SdkAuthoringIndex` so package
  validation and SDK authoring tests share the same fact extraction layer.
- Add authoring index JSON export only if builder/CI needs machine-readable
  output; v1 intentionally keeps the index in C++ types.
