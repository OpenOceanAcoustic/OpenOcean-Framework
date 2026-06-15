# 07 决策记录

## ADR-001 使用 C++ First 作为核心骨架

决策：核心数据结构、编译器、运行时、缓存、Provenance、插件 ABI 使用 C++ 优先实现。

原因：

- 性能要求。
- ABI 稳定。
- 声场和信号模型多为 C++/Fortran。
- Python 环境冲突不可避免。

## ADR-002 用户层采用 Blueprint，而不是直接暴露 DAG

决策：用户看到 Blueprint Graph，系统内部编译为 ExecutionPlan 和 DAG Task Graph。

原因：

- 低代码体验更接近 UE5 Blueprint。
- DAG 不适合表达控制流和事件。
- 执行层仍可利用 DAG 做并行和缓存。

## ADR-003 参数统一采用核心标准 + 扩展字段

决策：不设计一个覆盖所有模型的巨型参数结构。

原因：

- Bellhop、Kraken、RAM 能力不同。
- 多层海底、频散、多途、声压场输出差异大。
- 插件私有参数需要保留空间。

## ADR-004 SDK 先冻结 Manifest/Schema/PinType

决策：先冻结插件描述、节点描述、输入输出 Schema 和 PinType，再扩展高级 SDK。

原因：

- UI、Compiler、Runtime、Cache 都依赖这些契约。
- ABI 过早复杂化会增加返工。

## ADR-005 热更新不进入 MVP

决策：MVP 只做版本锁定和重启式更新，不做完整运行中热替换。

原因：

- 热更新复杂度高。
- 插件 ABI、缓存和 RunSnapshot 未稳定前做热更新风险过大。

## ADR-006 AI Agent 可实现模块，但高风险模块必须人工评审

决策：M00-M20 可交给 Agent 拆分实现，但 M02、M04、M05、M06、M10、M11、M19 必须人工评审。

原因：

- 这些模块决定长期架构稳定性。
- 错误会影响插件生态、结果正确性和复现可信度。
