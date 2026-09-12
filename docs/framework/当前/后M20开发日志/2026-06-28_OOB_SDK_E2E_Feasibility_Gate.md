# OOB SDK E2E Feasibility Gate

Date: 2026-06-28

## Status

Verified. This slice proves that an SDK-built OOB / OpenOcean-Bellhop plugin can be packaged, installed, resolved from the plugin store, executed through `api::Runner`, and recorded in RunSnapshot/HTML report.

## Goal

Prove the framework chain is connected:

```text
OpenOcean-Bellhop worker
  -> openocean_plugin_builder bellhop
  -> .apkg directory package
  -> openocean_plugin_installer
  -> plugin store registry
  -> runtime_host run-sample
  -> ProtocolWorkerRuntimeSpec
  -> Runner / RunContext / ProcessPool
  -> RunSnapshot / HTML report
```

## Code Facts

- `OpenOceanBellhopWorker.exe` exists in `E:\phD_sysu\Framework\OpenOcean-Bellhop\bin`.
- The worker responds to `openocean.process_worker.v2` health requests.
- `openocean_plugin_builder bellhop --worker <worker>` can build the Bellhop `.apkg`.
- `openocean_plugin_installer install <package.apkg> --store <store>` can install the package.
- `openocean_runtime_host probe --store <store>` can read the installed package registry.
- `openocean_runtime_host run-sample` now resolves the installed `.apkg` into `ProtocolWorkerRuntimeSpec`, installs the executor into `NodeExecutorRegistry`, and runs through `api::Runner`.
- Bellhop SDK package generation now includes a real minimal Ray smoke `samples/input.json` and a runnable single-node `samples/graph.json`.
- Bellhop worker stdout is protocol-clean: algorithm banner/timing output is captured as diagnostics, not emitted as stray NDJSON-breaking text.
- Shared artifact allocation metadata is tokenized before it reaches `SharedArtifactStore`.

## Closed Gap

The previous gap is closed. The installed package is now resolved from `registry.json` and package metadata into:

- `ProcessWorkerSpec`
- `ProcessPoolKey`
- `ProtocolWorkerRuntimeSpec`
- default node input payload from `samples/input.json`
- node executor registration for `Runner`

The runtime host still does not bypass `Runner`; it only adapts an installed package into the existing product execution path.

## Design Boundary

- No FastAPI implementation in this slice.
- No full `OpenOceanEngine` application facade in this slice.
- No unified acoustic physical payload contract in Core.
- No direct invocation of Bellhop internal C++ types from Framework runtime.
- No dependency on plugin private memory for pause/resume or reproducibility.

## Acceptance

Required commands:

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "sdk_toolchain|protocol_worker|runtime_host|oob|bellhop" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

Runtime probe:

```powershell
openocean_plugin_builder bellhop --output <temp>\bellhop.apkg --worker E:\phD_sysu\Framework\OpenOcean-Bellhop\bin\OpenOceanBellhopWorker.exe
openocean_plugin_installer install <temp>\bellhop.apkg --store <temp>\store
openocean_runtime_host run-sample --store <temp>\store --plugin openocean.acoustic.bellhop2d --snapshot <temp>\snapshot.json --report <temp>\report.html
```

Verified results:

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug -R "test_sdk_toolchain|test_protocol_worker_runtime|test_openocean_cli" --output-on-failure`: passed.
- `ctest --preset gcc-debug --output-on-failure`: passed, 60/60.
- `git diff --check`: passed for Framework and docs.
- Manual OOB chain produced `ok=true`, `stage=complete`, `status=succeeded`, `snapshot.json`, and `report.html`.

RunSnapshot now contains Bellhop plugin facts:

- `process.worker.plugin_id=openocean.acoustic.bellhop2d`
- `process.worker.plugin_version=0.1.0`
- `process.worker.abi_version=openocean.process.abi.v1`
- `process.worker.protocol=openocean.process_worker.v2`
- `process.worker.executable_digest=xxh256:*`
- `stable_abi.version=openocean.stable_abi.v1`
- `stable_abi.schema_id=openocean.bellhop2d.run_request.v1`
- `package.digest=xxh256:*`

## Follow-ups

- Next architecture slice: `OpenOcean Application Facade v1` for FastAPI/UI integration.
- Bellhop physical output schema, large result layout, and detailed TL/ray/arrival artifact semantics remain M20+N algorithm-plugin work.
- Framework should keep the current rule: UI/FastAPI submits graph/plugin operations to the engine facade; actual execution still flows through `Runner`, process worker runtime, shared artifact store, RunSnapshot, and report.
