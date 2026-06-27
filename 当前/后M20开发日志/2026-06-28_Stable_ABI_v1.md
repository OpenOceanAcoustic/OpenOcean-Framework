# 2026-06-28 Stable ABI v1

## Status

已实现并完成全量 `gcc-debug` 验收，待提交。

## Summary

本切片参考 `AUV_equipment` 的 wire/core/sdk/builder 分层思想，为 OpenOcean 增加 Stable ABI v1。运行期不再把 SDK typed payload、CLI JSON payload、插件内部 C++ 类型作为跨进程通信基底，而是统一归一为：

```text
PayloadEnvelope
  + openocean.stable_payload.v1 binary payload
  + ArtifactDescriptor / SharedArtifact descriptor
```

v1 不引入 TCP，不开放 in-process C++ ABI，不引入 FlatBuffers。当前采用 OpenOcean 自有 AUV-style binary codec：小端数值、长度前缀、固定字段顺序、schema/interface hash 守门。

## Code Facts

新增 Stable ABI wire 层：

- `cpp/include/openocean/wire/stable_abi.hpp`
- `cpp/src/wire/stable_abi.cpp`
- `cpp/tests/unit/wire/test_stable_abi.cpp`

SDK / builder / installer 接入：

- `cpp/include/openocean/plugin/sdk.hpp`
- `cpp/src/plugin/sdk.cpp`
- `cpp/tests/unit/plugin/test_sdk_toolchain.cpp`

Process worker / runtime 接入：

- `cpp/include/openocean/process/process_pool.hpp`
- `cpp/src/process/process_pool.cpp`
- `cpp/src/process/protocol_worker_runtime.cpp`
- `cpp/tests/helpers/process_pool_mock_worker.cpp`
- `cpp/tests/unit/process/test_process_pool.cpp`
- `cpp/tests/unit/process/test_protocol_worker_runtime.cpp`

## Stable ABI Contract

- `stable_abi_version`: `openocean.stable_abi.v1`
- `payload_encoding`: `openocean.stable_payload.v1`
- `PayloadEnvelope.kind`: `openocean.payload_envelope`
- transport:
  - `inline_base64` for small stable binary payloads inside NDJSON control messages.
  - `shared_artifact` for large payloads through framework-owned artifact descriptors.
- `interface_hash`: derived from canonical payload schema facts. Field order, field type, schema id/version changes all change the hash.
- `payload_digest`: derived from stable binary payload bytes and used by cache/snapshot audit.

## Design Boundary

本切片不做：

- 不把 OpenOcean 改成 TCP 框架。
- 不开放 C++ in-process ABI 给第三方插件。
- 不把 JSON 当成 runtime stable ABI，只允许 JSON 作为 CLI/authoring/SDK 输入入口，然后编码为 stable binary payload。
- 不定义统一水声物理 payload；Bellhop 等算法插件仍由自己的 schema 管理物理字段。
- 不把大型声场数组塞进 inline payload，大数据继续走 `SharedArtifact` / file artifact descriptor。

## Current Flow

```text
SDK interface_bind typed fields
  -> canonical payload schema
  -> interface_hash
  -> generated interfaces/<schema_id>.json
  -> .apkg package.json stable_abi_version + payload_encoding + interfaces[]
  -> installer registry stable ABI facts

Runtime / process path
  -> PayloadEnvelope JSON control payload
  -> openocean.process_worker.v3
  -> mock worker validates envelope and digest
  -> ProtocolWorkerRuntime records stable ABI facts in RunSnapshot attributes
```

## Acceptance

已执行：

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
git diff --check
```

结果：

- `gcc-debug` 全量构建通过。
- `ctest --preset gcc-debug` 60/60 通过。
- `git diff --check` 通过，仅有 Git 的 LF/CRLF 工作区提示。

## Follow-ups

- CLI 若未来新增外部 payload 输入文件，应先按 schema 校验 JSON，再编码为 `PayloadEnvelope`，不能把 JSON 直接当 runtime wire contract。
- Bellhop 首轮可先把 `from_json` payload 适配到 envelope；TL/pressure/ray/arrival 的结构化 shared artifact layout 仍需在算法输出 schema 拍定后细化。
- 后续 installer 可增加独立 `openocean_plugin_builder inspect --stable-abi` 视图，便于人工审计 `.apkg` interface hash。
