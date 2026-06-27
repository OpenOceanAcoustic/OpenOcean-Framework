# AGENTS.md

本文件是 OpenOcean Framework docs 仓库的长期思想钢印。执行任务时，优先读取根 README、本文档、`当前/` 下的事实源，再读取代码仓库实际实现。

## 事实源优先级

1. 代码仓库当前实现、测试结果、最近提交。
2. 本仓库 `AGENTS.md`。
3. `当前/` 下的 Markdown 事实源。
4. `网页/` 下的当前 HTML 预览。
5. `归档/` 下的历史材料。

`归档/` 是只读历史证据，不是当前需求源。除非用户明确要求追溯历史，不得用归档文件推翻当前事实源。

## 当前产品主线

OpenOcean M00-M20 是通用 Blueprint-style simulation framework：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> Runner
  -> DAG Runtime
  -> Cache
  -> RunSnapshot
  -> CLI / HTML Report / E2E Gate
```

ComfyUI-like dataflow 是可参考子集，长期产品形态更接近 UE5 Blueprint：typed pins、data flow、execution/control flow、subgraph、debug/provenance、可保存、可复现、可审计的图。

## 设计边界

- Core 只定义通用图、类型、schema、manifest、compiler、runtime、cache、snapshot、report、version governance、SDK 接入边界。
- Core 不统一水声物理 payload，不猜 Bellhop/RAM/Kraken/PE/AI provider 的专属输入输出。
- Payload 由插件作者定义，框架只审计可序列化、schema/version、adapter、cache、diagnostic、snapshot。
- Adapter 是一等模块，官方、社区、供应商 adapter 使用同一套 manifest、registry、validation、cache、diagnostic、snapshot 规则。
- YAML 只用于 manifest/config/graph draft 等 authoring 场景。Runtime payload、cache fingerprint、RunSnapshot、compiled ExecutionPlan 语义使用 typed structs 和 JSON semantic objects。

插件连接优先级：

```text
Direct field binding
  -> Declarative mapping
  -> Registered adapter module
  -> Custom adapter module
  -> Structured refusal
```

## 产品入口约束

- CLI、UI、SDK、Python、Command 不得绕过 Runner。
- Runtime 不直接执行 Graph，必须执行 GraphCompiler 产出的 ExecutionPlan。
- 报告事实源只能是 RunSnapshot，不能读取临时日志拼报告。
- 缓存 key 必须纳入 payload、schema、adapter、mapping、plugin/version、generation 等事实。

## Process Isolation Rule

进程级插件是默认安全边界。不要用主进程 DLL 热卸载、嵌入 Python、pybind-only 执行路径替代进程隔离。

`openocean::process::ProcessPoolManager` 是 M08/M09 进程型插件基础设施补丁：它是安全边界内的性能优化，不是第二条 Runtime 路径。未来接入 PythonWorker、CommandRuntime 或 SDK-installed plugins 时，必须继续经过 Manifest、Schema、PinType、Adapter、Runner、VersionLock、Cache、RunSnapshot 和 M20 E2E 门禁。

## SDK Rule

SDK Toolchain 是 post-M20 插件基础设施收口切片，不是 M21。`interface_bind -> manifest/schema/stub -> apkg -> installer -> registry generation -> Runner/RunSnapshot` 是开发者路径。SDK 不重定义水声物理 payload。

## M20+N Acoustic Domain Rule

水声核心算法后开发，进入 M20+N：Source/SL、Environment、Propagation/TL、Noise/Reverberation、Receiver、Signal Synthesis、Signal Processing、Detection/Inversion 等通过插件包和 adapter 接入。M00-M20 不因水声字段未冻结而阻塞。

## Completion Rules

- 改当前事实源时，同步检查 README、AGENTS、`当前/` 和当前 HTML。
- 影响 ABI、Schema、Cache、RunSnapshot、Runner、SDK、Process Runtime 的变更必须有测试或明确的后续验收计划。
- 声称 95% 功能覆盖必须有 feature matrix；声称 100% 测试通过必须说明执行的测试门禁。
- 不要把历史压缩包解压回默认阅读路径，除非用户明确要求恢复历史现场。
