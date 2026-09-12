# Real OOB Interface Bind and SHD Closure v1

## 审计结论

本切片纠正了早期 `OOB Demo` 假 fixture 的口径。当前产品演示链路使用真实 OOB
worker，而不是 Framework 内置算法或伪造 `.dat` 输出：

```text
test_payload/MunkB_Coh.json
-> OOB interface_bind
-> official openocean_add_plugin()
-> official openocean_plugin_builder
-> oob_demo.apkg
-> Studio schema-driven node card
-> OOB.Run process worker
-> shared-memory .shd artifact
-> OOB Artifact Adapter
-> File Export
-> exports/results/oob-output.shd
```

Framework 不定义 `Bellhop2D` 产品节点。OOB 在 Studio 中以第三方插件身份显示为
`OOB`，manifest node id 为 `OOB.Run`。OOB 内部算法实现名称不是 Core 蓝图契约。

## Interface Bind 事实

`OpenOcean-Framework-Plugin-Bellhop/plugins/oob_demo/binding.cpp` 在 descriptor export 阶段读取固定的
`samples/MunkB_Coh.json`，该文件复制自 `E:/phD_sysu/Framework/test_payload/MunkB_Coh.json`。
binding 声明以下 16 个独立输入字段：

1. `NumThreads`
2. `freq`
3. `Title`
4. `is_Velocity`
5. `Box`
6. `deltas`
7. `RecvRange`
8. `RecvDepth`
9. `SrcDepth`
10. `Angles`
11. `Beam`
12. `Boundary`
13. `SSP`
14. `ReflCoef`
15. `SBP`
16. `RunType`

每个字段进入 Canonical `openocean.plugin_package_spec.v1`，包含 type、required、default、
widget、group、unit、enum 和 connectable 元数据。Studio 不硬编码 OOB 字段，而是依据安装包
schema 自动生成 16 个 input sockets、字段控件以及 `summary/artifacts/diagnostics` 三个 output
sockets。

## 打包与运行边界

- OOB 工程不再包含自定义 `package_builder.cpp`。
- `openocean_add_plugin()` 自动编译 descriptor exporter、生成 Canonical JSON，并调用官方
  Builder 生成 ZIP `.apkg`。
- `oob_demo.apkg` 包含真实 `OpenOceanBellhopWorker.exe` 及其运行依赖。
- OOB 请求通过 process worker v2 传入内存 JSON，不要求导出输入文件。
- 大型 `.shd` 输出由 Framework `SharedArtifactStore` 分配共享内存；OOB 只提交 descriptor、
  bytes 和 digest。
- Adapter 从 OOB 专属 artifact 数组选择 `.shd` 并验证共享内存 descriptor。
- File Export 读取共享 artifact，只允许写入 Engine `export_root` 下的相对路径，并记录
  `relative_path/bytes/sha256` provenance。

## Console 与审计事实

OOB worker 返回的 `diagnostics` 数组由 `ProtocolWorkerRuntime` 有界提取：最多 64 条，每条
最多 4096 bytes，并绑定 run id 和 node id。该信息进入：

- `RunContext::DiagnosticSink`
- `EngineRunStatus.diagnostics`
- `RunSnapshot.diagnostics`
- FastAPI run response
- Studio Output/Log

Studio 完成运行后默认保持在 Log，而不是自动切换到 HTML Report，因此开发者可以直接看到
类似 `Total time: 664 milliseconds` 的真实 OOB console 信息。

## 验收证据

2026-07-13 已执行：

- OOB CMake `apkg` target：三个压缩包成功生成。
- `openocean_plugin_builder inspect`：`openocean.demo.oob@1.1.0`，22 files。
- Framework GCC Debug build：通过。
- CTest：`101/101` 通过。
- Python/FastAPI：`25 passed, 1 skipped`。
- Studio Vitest：`19/19` 通过。
- TypeScript + Vite production build：通过。
- Chromium real E2E：`1/1` 通过。

真实浏览器 E2E 从空 plugin store 执行：安装三包、拖入 OOB/Adapter/File Export、验证
16 个输入 socket、修改 `NumThreads/freq`、完成两条字段连线、Validate、Run、显示 OOB
console、导出约 4.09 MiB 的 `results/oob-output.shd`，并验证 Snapshot 中三插件版本、worker
digest、field binding provenance、export relative path、bytes 和 SHA-256。

## 当前不足

- OOB 复杂 JSON 字段当前作为整体 socket 和单行 JSON 控件，尚未递归展开对象子字段。
- 卡片包含 16 个输入字段，信息密度较高；后续应增加分组折叠和端口搜索，但不能隐藏契约。
- `.shd` 当前只验证生成、传输、digest 和导出，不在本切片审计物理数值正确性。
- Adapter 选择器当前以 `.shd`/native filename/media type 匹配，后续可增加更强的 OOB
  artifact semantic tags。
- OOB 工程仍以本地路径选择真实 worker；发行时需要改为显式 CMake 参数或安装后的 SDK
  toolchain discovery，避免写死开发机路径。

## 状态

`Functionally Verified`。该状态证明真实 OOB 插件蓝图链路已经导通，不等价于发行认证、
算法物理认证或 PBE-09 完成。
