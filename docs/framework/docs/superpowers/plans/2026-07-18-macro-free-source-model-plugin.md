# Macro-Free Source Model Plugin Refactor Implementation Plan

> Date: 2026-07-18
>
> Status: Core/model/plugin source-link slice verified; product migration pending

## Goal

Refactor the OpenOcean Bellhop reference plugin into a clean SDK example in which an existing C++ model is linked as a normal CMake library, a macro-free C++ factory describes the plugin, and the official Builder produces certified `.apkg` files.

The target developer path is:

```text
Existing C++ model library
-> typed Request/Response and ADL codec
-> normal C++ plugin factory
-> SDK-generated exporter and worker host
-> official Builder and Validator
-> immutable .apkg
```

The Framework Core must remain domain-neutral. Bellhop and SHD semantics belong only to the reference plugin repository.

## Repository Boundaries

| Repository | Change ownership |
| --- | --- |
| `OpenOcean-Framework-Core` | Macro-free SDK API, generated exporter/worker sources, CMake helpers, SDK tests |
| `OpenOcean-Bellhop` | Subproject-safe `OpenOceanBellhop::Model` target and in-memory model API |
| `OpenOcean-Framework-Plugin-Bellhop` | Package-oriented Demo source, typed contracts, executors, samples, tests |
| `OpenOcean-Framework-Studio` | New package/node IDs and template-driven Demo expectations only |
| `OpenOcean-Framework-Distribution` | Component lock, bundled package names and portable E2E |
| `OpenOcean-Framework-Docs` | Design, implementation evidence and closure audit |

User changes already present in `OpenOcean-Bellhop` must be preserved and extended. Generated build directories and other untracked outputs must not enter commits.

## Commit 1: Macro-Free Binding Export

### Core SDK changes

- Remove `OPENOCEAN_PLUGIN_BINDING`, `OPENOCEAN_DETAIL_JOIN` and `OPENOCEAN_DETAIL_JOIN_IMPL`.
- Require an ordinary factory declaration in a public plugin header.
- Change the generated spec exporter to include that header and invoke a configured qualified factory function.
- Extend `openocean_add_plugin()` with explicit `BINDING_HEADER`, `BINDING_SOURCE` and `FACTORY_FUNCTION` arguments.
- Fail CMake configuration for missing files, invalid qualified identifiers, non-`.apkg` output or output path escape.
- Migrate the external SDK smoke project to the normal factory function.
- Add a first-party SDK source scan that rejects `#define` in controlled public/generated paths.

### Verification

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "sdk|plugin_builder" --output-on-failure
```

## Commit 2: Typed C++ Model Plugin Host

### Core SDK changes

- Add `CppModelPluginDefinition<Request, Response>` and `make_cpp_model_plugin()`.
- Reuse recursive ADL codecs for typed payload serialization.
- Add SDK-owned process worker v3 dispatch for health, run, reset and shutdown.
- Convert exceptions, malformed payloads and artifact failures to structured diagnostics.
- Generate a worker `main` and spec exporter from the same factory.
- Add `openocean_add_cpp_model_plugin()` that links the plugin adapter and supplied model target.

### Safety rules

- No model pointer crosses the process boundary.
- Large data crosses only through Framework-managed artifact descriptors.
- Worker request IDs, message bounds, timeouts and cleanup use existing runtime contracts.
- The SDK-owned generated source is also macro-free.

### Verification

- External SDK fixture with an arithmetic model.
- Health/run/reset/shutdown tests.
- Invalid envelope, exception and artifact failure tests.

## Commit 3: Subproject-Safe Bellhop Model

### Bellhop changes

- Export `openocean_bellhop_model` and alias `OpenOceanBellhop::Model`.
- Limit the target to algorithm, parameter, JSON-memory input and result access sources.
- Exclude CLI, Python, DLL wrappers, Framework workers and SHD writer code.
- Use target-local include paths, language level, compile options and definitions.
- Do not change parent output directories or global flags when used by `add_subdirectory()`.
- Preserve optional standalone targets.

### Verification

- Build Bellhop as the top-level project.
- Build it from a clean parent smoke project using `add_subdirectory()`.
- Confirm `OpenOceanBellhop::Model` has no OpenOcean SDK dependency.

## Commit 4: Package-Oriented Bellhop Demo

### Directory migration

Create:

```text
packages/bellhop_compute/
  model/openocean_bellhop/
  plugin/include/openocean/bellhop/
  plugin/src/
  samples/
  tests/
packages/bellhop_shd_writer/
  model/include/
  model/src/
  plugin/include/openocean/bellhop/
  plugin/src/
  tests/
scenarios/
scripts/
```

- Use a pinned Bellhop submodule in clean CI/distribution builds.
- Support an explicit local model source override for development only.
- Remove the external `OpenOceanBellhopWorker.exe` imported target.
- Use Google C++ naming in all new adapter code.
- Keep model-source naming untouched.

### Hard identity cut

- `openocean.bellhop.compute` / `Bellhop.Compute` / `bellhop_compute.apkg`
- `openocean.bellhop.shd_writer` / `Bellhop.ShdWriter` / `bellhop_shd_writer.apkg`
- Both package versions start at `0.1.0`.
- Remove all old `openocean.demo.oob*`, `OOB.Run`, `OOB.ShdWriter` and old schema IDs from current source, fixtures and product tests.

### Verification

- Clean repository plus SDK bundle builds both APKGs.
- Builder inspect and APKG Validator report only the new identities.
- No custom package builder, ZIP logic, registry writer or sibling executable path exists.

## Commit 5: Product Contract Migration

- Update Studio fixtures and template expectations to package-provided Bellhop identities.
- Update Distribution component lock and bundled package names.
- Update browser scenarios and product E2E to `Bellhop.Compute -> Bellhop.ShdWriter`.
- Confirm plugin cards continue to derive display name, fields, sockets and widgets from APKG metadata.
- Remove historical Demo aliases rather than maintaining compatibility before v0.0.1.

## Commit 6: Closure And Evidence

Run:

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
python -m pytest py/tests -q
npm --prefix ui run test
npm --prefix ui run build
git diff --check
```

Then run the cross-repository Demo:

```text
export SDK
-> build bellhop_compute.apkg
-> build bellhop_shd_writer.apkg
-> validate and install
-> Studio creates nodes from APKG metadata
-> run compute-to-SHD graph
-> verify SHD, Snapshot, Report and diagnostics
```

The closure report must list exact commits, commands, APKG digests, model source commit and any remaining blocked certification lane. No repository may be called complete merely because its local unit tests pass.

## Explicit Non-Goals

- No in-process plugin ABI.
- No Bellhop schema in Framework Core.
- No automatic physical conversion in mapping.
- No user-authored package ZIP or manifest implementation.
- No framework-wide rename of historical Bellhop model code.
- No compatibility aliases for pre-release Demo IDs.

## Execution Discipline

- Each repository is committed independently.
- Existing dirty Bellhop files are read and extended, never reverted.
- `build-*`, `artifacts/`, `node_modules/` and package outputs are never committed.
- Distribution locks are updated only after the referenced repository commits exist.
- No push is performed unless explicitly requested.
