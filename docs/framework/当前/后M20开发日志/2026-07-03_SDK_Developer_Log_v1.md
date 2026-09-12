# SDK Developer Log v1

Date: 2026-07-03

## Status

Implemented and targeted-tested.

## Purpose

This slice adds an SDK-level developer log contract for plugin authors. The goal is to make plugin development easier to inspect without turning ad-hoc logs into the framework truth source.

The current Bellhop chain already proves:

```text
SDK -> apkg -> installer -> plugin store -> runtime resolver -> Runner -> worker -> RunSnapshot -> HTML report
```

The runtime result in RunSnapshot is currently represented as an output artifact summary: schema id, content type, digest, and size. Bellhop physical result decoding is intentionally left for a later Bellhop output decoder / artifact layout slice.

## Code Facts

- Public SDK API:
  - `openocean::plugin::SdkLogLevel`
  - `openocean::plugin::SdkLogOptions`
  - `openocean::plugin::InterfaceBindBuilder::sdk_log(...)`
- Package metadata:
  - `.apkg/package.json.sdk_log`
  - plugin store `registry.json.packages[].sdk_log`
- Runtime provenance:
  - node attributes `sdk.log.enabled`
  - node attributes `sdk.log.minimum_level`
  - node attributes `sdk.log.relative_log_path`
  - node attributes `sdk.log.max_bytes_per_run`
- Generated SDK files when enabled:
  - `logs/README.md`
  - `logs/openocean_sdk.log.example`
- Bellhop SDK package now declares developer log policy by default.

## Boundary

- SDK developer logs are not the audit truth source.
- RunSnapshot remains the source for run outcome, node status, diagnostics, cache facts, version facts, and output descriptors.
- HTML reports must continue to read from RunSnapshot, not from temporary log files.
- Log paths must stay package-local under `logs/`.
- Log byte budget is bounded; v1 rejects zero-size or oversized declarations.
- Large algorithm outputs must be returned as framework-owned artifacts, not only written to logs.

## Acceptance

Executed:

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_sdk_toolchain|test_plugin_sdk|test_openocean_cli|test_openocean_app_host|test_openocean_engine" --output-on-failure
```

Result:

```text
targeted tests: 5/5 passed
```

## Follow-ups

- Add Bellhop output decoder / artifact layout so reports can show human-readable physical result summaries.
- Route process worker stderr/stdout summaries into diagnostics only when allowed by SDK log policy.
- Keep raw large payloads and arrays outside logs; use SharedArtifact descriptors and snapshot facts.
