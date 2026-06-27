# 执行计划

这里按日期保存评审后的执行方案。

## 当前执行计划

| 路径 | 内容 |
| --- | --- |
| `2026-06-27_ProcessPool_v1/` | Process Pool v1 基础设施回填，作为 M08/M09 进程型插件安全边界内的 opt-in 池化能力，不接入生产 Runtime |
| `2026-06-27_SDK_Toolchain_v1/` | SDK Toolchain v1，明确 interface_bind、manifest/schema/stub 生成、.apkg 打包和 installer 注册链路 |
| `2026-06-21_M13_PayloadSchema与Adapter一等模块实施方案/` | M13 后续实施方案，确立 Payload Schema、ArtifactRef、Field Binding、Adapter 一等模块、插件编辑器/SDK/市场治理玩法 |
| `2026-06-20_M12.4_ControlFlowRuntime收口方案/` | M12.4 Control Flow Runtime 收口，补 If Runtime 分支执行、Optimizer 明确不支持诊断，并保持控制节点审计事实完整 |
| `2026-06-20_M12.3_ControlFlowRuntime调度实施方案/` | M12.3 Control Flow Runtime 调度，让 ForEach/While/SubWorkflow 在正式 DAGExecutor 中执行受控子计划并记录迭代 provenance |
| `2026-06-20_M12.2_ControlFlow编译与快照接入方案/` | M12.2 Control Flow 编译与快照接入，把控制语义纳入 Blueprint Graph、ExecutionPlan 和 RunSnapshot 节点 attributes |
| `2026-06-20_M12_ControlFlow第一切片实施方案/` | M12 Control Flow 第一切片，建立 If/ForEach/While/SubWorkflow/StopCondition/IterationState 控制流核心，为 UE5 Blueprint-like 控制节点打底 |
| `2026-06-20_M09.4_PythonRunSnapshot同步方案/` | M09.4 Python Worker 与 RunSnapshot/cache provenance 同步，补环境指纹、pipe contract、artifact descriptor 和 cache hit 事实恢复 |
| `2026-06-20_M09.3_PythonEnvResolver与Artifact闭环方案/` | M09.3 Python Worker 环境解析器与 artifact 数据面闭环，补并行环境隔离、文件型 DataRef descriptor 回写和防御性校验 |
| `2026-06-20_M09_PythonPipeContract收口方案/` | M09 Python Worker 管道契约收口，显式建模 stdin/stdout/stderr pipe、NDJSON framing、UTF-8 JSON encoding 与 artifact 数据面 |
| `2026-06-20_M09_PythonWorker第一切片实施方案/` | M09 Python Worker 第一切片，采用进程隔离、NDJSON 控制面、artifact 数据面，明确功能覆盖率 95% 与测试 100% 门禁 |
| `2026-06-20_M08_CommandRuntime验收收口方案/` | M08 Command Runtime 验收收口，补 Command Manifest/Schema/PinType、Blueprint E2E smoke、示例目录和防御性负例 |
| `2026-06-20_M08_CommandRuntime第一切片实施方案/` | M08 Command Runtime 第一切片，建立 mock EXE 命令节点运行闭环、staging、stdout/stderr、exit code、timeout 与 Runtime adapter |
| `2026-06-19_M11_Runtime自动快照收口方案/` | M11.2 Runtime 自动快照收口方案，补正式 ExecutionPlan 每次运行自动生成并落盘 RunSnapshot、plan/input/output digest 与诊断闭环 |
| `2026-06-19_M11_RunSnapshot第一切片执行方案/` | M11 Provenance / RunSnapshot 第一切片执行方案，新增可审计运行快照、Runtime 事件/诊断/cache 事实源、JSON round-trip 与原子写入 |
| `2026-06-19_M10缓存指纹收口执行方案/` | M10 Cache Fingerprint 收口切片，补第一次运行写 cache、第二次运行自动命中并恢复输出、总量策略和刷新驱逐 |
| `2026-06-19_M10缓存指纹第二切片开发日志/` | M10 Cache Fingerprint 第二切片开发日志，补 Runtime cache hit、metadata、policy 和并发安全 |
| `2026-06-19_M10缓存指纹第一切片实施方案/` | M10 Cache Fingerprint 第一切片实施方案，补齐稳定指纹、ExecutionPlan 语义摘要、CacheStore 防腐与覆盖率门禁 |
| `2026-06-19_M07最小联通收口执行方案/` | M07 Builtin Nodes 最小联通门禁收口方案，补齐 E2E、provenance、missing executor 和 round-trip |
| `2026-06-19_里程碑提交完成与未完成标记/` | 本次 M06/M07/ThreadPool 提交的完成项、未完成项、验证结果和后移边界 |
| `2026-06-19_M07_BuiltinNodes_95完成度实施方案/` | M07 Builtin Nodes 95% 完成候选实施方案，要求内置节点走完整契约链路并拉满防御性编程 |
| `2026-06-19_M06_Runtime收尾修复执行方案/` | M06 Runtime 第一切片审计后的 P1 收尾修复方案，并校准 UE5 Blueprint 式低代码图系统目标 |
| `2026-06-18_M05完成后M06_Runtime对接执行计划/` | M05 Graph Compiler 完成后，M06 DAG Runtime 对接正式 ExecutionPlan v0 的执行计划 |
| `2026-06-18_防御性编程开发过程约束/` | 防御性编程开发门禁，要求每个里程碑切片覆盖输入校验、失败路径、结构化诊断、round-trip 与负例测试 |
| `2026-06-18_固定数据契约与SDK_UI转译方案/` | 固化“Core 固定契约、SDK 封装转译、UI Mapping Editor”的架构决议，并作为 M03-M05 后续 agent 开发约束 |
| `2026-06-18_M01收口与M02-M05契约骨架实施方案/` | 根据最新 git 记录和代码事实，把 M01 作为实现候选收口，并给出 M02-M05 的下一步实施方案 |
| `2026-06-17_被动声纳方程数据契约重整计划/` | 根据被动声纳方程架构审计调整 M01-M05/M12/M13/M17/M18 的节点契约解释与校验计划 |
| `2026-06-17_M01-M05_契约骨架与可编译工作流执行计划/` | 2026-06-17 基于 C++ 工作包与历史网页规划形成的下一里程碑 M01-M05 契约骨架计划 |
| `2026-06-16_基础设施代码审计与加固计划/` | 2026-06-16 基于本轮基础设施代码审计形成的 M00 加固计划 |
| `2026-06-15_评审后执行计划/` | 2026-06-15 产品架构评审后的任务拆分、agent 队列、评审门禁和风险清单 |

执行计划用于回答三个问题：

1. 下一步先做什么。
2. 哪些任务可以交给 agent。
3. 哪些地方必须人工评审。


