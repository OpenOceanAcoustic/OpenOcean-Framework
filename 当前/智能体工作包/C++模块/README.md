# OpenOcean C++ First M0-M20 Agent 模块文档索引

本目录是 C++ First 版本的 M0-M20 实施文档集合。每个模块都按 Agent 可执行工作包编写，包含目标、依赖、边界、文件拆分、关键类、实现步骤、失败模式、测试矩阵、覆盖率要求、验收标准和评审关注点。

## 1. 总体原则

- C++ 是核心骨架：Core Types、Schema、Blueprint Graph、Graph Compiler、DAG Runtime、Plugin ABI、Cache、Provenance 和基础设施优先由 C++ 实现。
- Python 是可选 Worker：用于算法桥接、实验性插件和低代码扩展，不嵌入主进程作为核心依赖。
- UI 是表达层：用户看到类似 UE5 Blueprint 的图；执行时由 Compiler 生成 ExecutionPlan 和可调度 DAG。
- 插件是边界：C++ 插件、EXE 插件、Python Worker 都必须通过 Manifest、Schema、PinType 和 Runtime Adapter 接入。
- 文档是契约：Agent 实现模块时，必须遵循对应模块文档中的边界和验收标准。
- 领域主线围绕声纳方程：Source/SL、Environment、Propagation/TL、Noise/Reverberation/NL、Receiver/Array/DI、Signal Synthesis、Signal Processing、Detection/Inversion 都必须通过可解释的节点契约对外抽象；不要求异构模型输出同一个统一物理数据本体。

## 2. 推荐执行顺序

`	ext
M00 -> M01 -> M02 -> M03 -> M04 -> M05 -> M06 -> M07
    -> M10 -> M11 -> M08 -> M09 -> M12 -> M13 -> M14
    -> M15 -> M16 -> M17 -> M18 -> M19 -> M20
`

其中 M10/M11 可与 M08/M09 前后交错，但 Runtime 接入缓存和 Provenance 前不建议开始大规模真实模型适配。

## 3. 模块索引

| 模块 | 文档 | 主题 |
| --- | --- | --- |
| M00 | [M00_cpp_project_scaffold_quality_gate.md](M00_cpp_project_scaffold_quality_gate.md) | 项目骨架与质量门禁 |
| M01 | [M01_cpp_core_datatypes.md](M01_cpp_core_datatypes.md) | C++ 核心数据类型 |
| M02 | [M02_cpp_schema_plugin_manifest.md](M02_cpp_schema_plugin_manifest.md) | Schema 与插件 Manifest |
| M03 | [M03_cpp_blueprint_graph.md](M03_cpp_blueprint_graph.md) | 蓝图图模型 |
| M04 | [M04_cpp_pin_type_system.md](M04_cpp_pin_type_system.md) | Pin 类型系统 |
| M05 | [M05_cpp_graph_compiler.md](M05_cpp_graph_compiler.md) | Graph Compiler |
| M06 | [M06_cpp_dag_runtime.md](M06_cpp_dag_runtime.md) | DAG Runtime |
| M07 | [M07_cpp_builtin_nodes.md](M07_cpp_builtin_nodes.md) | 内置节点 |
| M08 | [M08_cpp_command_runtime.md](M08_cpp_command_runtime.md) | 命令型插件运行时 |
| M09 | [M09_python_worker_bridge.md](M09_python_worker_bridge.md) | Python Worker 桥接 |
| M10 | [M10_cpp_cache_fingerprint.md](M10_cpp_cache_fingerprint.md) | 缓存与指纹 |
| M11 | [M11_cpp_provenance_runsnapshot.md](M11_cpp_provenance_runsnapshot.md) | Provenance 与 RunSnapshot |
| M12 | [M12_cpp_control_flow.md](M12_cpp_control_flow.md) | 控制流与子工作流 |
| M13 | [M13_cpp_channel_signal_chain.md](M13_cpp_channel_signal_chain.md) | 节点契约解释器 |
| M14 | [M14_cpp_bellhop_wrapper.md](M14_cpp_bellhop_wrapper.md) | Bellhop 包装器 |
| M15 | [M15_cpp_cli_tools.md](M15_cpp_cli_tools.md) | CLI 工具 |
| M16 | [M16_cpp_网页_report.md](M16_cpp_网页_report.md) | HTML 报告 |
| M17 | [M17_cpp_runner_api.md](M17_cpp_runner_api.md) | Runner API |
| M18 | [M18_react_flow_cpp_integration.md](M18_react_flow_cpp_integration.md) | React Flow 与 C++ 集成 |
| M19 | [M19_cpp_hot_reload_versioning.md](M19_cpp_hot_reload_versioning.md) | 热更新与版本治理 |
| M20 | [M20_cpp_e2e_regression.md](M20_cpp_e2e_regression.md) | 端到端回归 |

## 4. Agent 执行协议

1. 读取本 README。
2. 若任务涉及声学领域契约，先读取 `评审/2026-06-17_被动声纳方程工作流系统架构审计/README.md` 与 `执行计划/2026-06-17_被动声纳方程数据契约重整计划/README.md`。
3. 读取目标模块文档。
4. 检查上游依赖是否存在。
5. 只修改目标模块声明的文件区域，除非依赖修补是必要的。
6. 先写测试或测试夹具，再实现核心逻辑。
7. 更新 CMake target。
8. 运行模块测试和相关 smoke test。
9. 输出变更摘要、测试结果、未覆盖风险。

## 5. 质量门禁

- 核心逻辑覆盖率目标 95%。
- 所有失败路径必须有测试。
- 影响 ABI、Schema、缓存、RunSnapshot 的修改必须有回归测试。
- 不允许为了通过测试而把跨模块逻辑塞进 util。
- 不允许让插件直接依赖 cpp/src 内部实现。
## Post-M20 SDK Toolchain Slice

SDK Toolchain v1 is a post-M20 SDK subsystem closure slice, not M21. It hardens
the existing `plugin/sdk` foundation into a developer-facing flow:

```text
interface_bind
  -> generated manifest / schema / stubs
  -> .apkg directory package
  -> installer registration
  -> HotReloadManager generation
  -> Runner / RunSnapshot / E2E gate
```

Agents must treat SDK Toolchain work as plugin infrastructure. It must not
redefine the M20+N acoustic algorithm plan, must not invent a universal physical
payload, and must not bypass Manifest, Schema, Adapter, Runner, VersionLock,
Cache, or RunSnapshot contracts.

## Post-M20 Process Pool Infrastructure Backfill

Process Pool v1 is a post-M20 infrastructure backfill for M08/M09 process-based
plugins, not M21 and not an acoustic algorithm module. It keeps process-level
isolation as the safety boundary while reducing cold-start overhead for
future Python, command, MATLAB, AI, and external model workers.

```text
future process executor
  -> ProcessPoolManager
  -> WorkerLease
  -> PersistentProcessWorker
  -> openocean.process_worker.v1 NDJSON stdio
```

Agents must treat this as opt-in process infrastructure. It is not yet wired
into PythonWorker or CommandRuntime. Any future runtime integration must keep
Runner, Manifest, Schema, PinType, Adapter, VersionLock, Cache, RunSnapshot,
M19 generation, and M20 E2E regression gates intact.
