# OpenOcean Framework Agent Guide

This repository is the implementation workspace for the OpenOcean Framework.
The adjacent documentation repository is:

`E:\phD_sysu\OpenOcean\OpenOcean-Framework-docs`

Agents must read the relevant execution plan and work package before changing
code. For C++ work, start with the current post-review execution plan and the
current C++ agent work package in the docs repository.

Useful lookup commands:

```powershell
rg --files E:\phD_sysu\OpenOcean\OpenOcean-Framework-docs
rg "M00|CMake|Quality Gate" E:\phD_sysu\OpenOcean\OpenOcean-Framework-docs
```

## Current Scope

The C++ module is the core implementation path. Python is optional worker
infrastructure and must not become a required in-process dependency for the
core runtime. UI work is downstream of stable schema, graph, compiler, and
runtime contracts.

## Repository Layout

- `cpp/include/openocean`: public C++ API headers only.
- `cpp/src`: internal C++ implementation files.
- `cpp/tests`: unit, integration, and smoke tests.
- `cpp/cmake`: CMake options, compiler settings, and test registration.
- `cpp/third-party`: vendored dependencies.
- `examples`, `scripts`, `ui`: non-core supporting areas.

Do not let plugins include files from `cpp/src`. Public contracts must live
under `cpp/include/openocean`.

## Required Workflow

1. Read the target module document before editing.
2. Check upstream dependencies and use only test/example mocks when upstream
   implementation is not available.
3. Keep changes inside the declared module boundary unless a dependency fix is
   required.
4. Add or update focused tests for core logic and failure paths.
5. Update CMake targets when files or tests are added.
6. Run the relevant configure, build, and test commands.
7. Report changed files, tests, validation commands, uncovered risks, and
   whether human review is needed.

## Quality Gates

The documented M00 acceptance commands are:

```powershell
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

Until the root CMake entry point exists, use the C++ subproject command only as
a diagnostic fallback:

```powershell
cmake -S cpp -B build_cpp
cmake --build build_cpp
ctest --test-dir build_cpp
```

The root-level commands remain the project acceptance gate.

## Guardrails

- Do not delete archived documentation or work-package directories.
- Do not change C ABI, schema, pin type, cache fingerprint, or RunSnapshot
  contracts without explicit tests and review.
- Do not bypass schema and pin type validation.
- Do not hide cross-module logic in a generic utility area.
- Do not submit core logic without tests.
- Do not add network dependency fetching when a vendored dependency is already
  present.
- Keep generated build output out of commits.

## Encoding

Use UTF-8 for source and documentation. On Windows/MSVC, ensure C++ files with
non-ASCII comments compile cleanly under the configured warning policy.
