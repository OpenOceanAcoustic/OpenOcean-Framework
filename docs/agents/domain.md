# Domain Docs

本仓库是 OpenOcean 的单一文档事实源，保存产品、架构、评审、执行计划、里程碑状态和 Agent 工作包。

实现代码仓库是：

`E:\phD_sysu\Framework\OpenOcean-Framework`

## 读取规则

执行架构、诊断、TDD 或重构类任务前，优先读取：

- `当前/里程碑状态/`
- `当前/智能体工作包/C++模块/`
- `执行计划/`
- `评审/`

同一主题有多份计划时，以最新日期的执行计划为准；若最新计划与实现代码不一致，必须显式说明差异，并把“文档状态追平代码”列为任务的一部分。

## 领域词汇

输出中优先使用这些项目词汇：C++ First、Core Datatypes、Schema、Plugin Manifest、Blueprint Graph、Pin Type System、Graph Compiler、ExecutionPlan、DAG Runtime、Cache、RunSnapshot、DomainRole、Capability、PhysicalAssumption、Source、Environment、PropagationProduct、Noise、Reverberation、Receiver、Signal Synthesis、Processing、Detection、Inversion。

## 决策记录

如果后续新增 `CONTEXT.md`、`CONTEXT-MAP.md` 或 ADR 目录，本文件不需要重写；工程技能应在读取上述当前事实源后，再读取相关上下文和 ADR。
