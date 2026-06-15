# OpenOcean 执行方案

> 导出日期：2026-06-13
> 工作目录：`e:\phD_sysu\OpenOcean\OpenOcean-Framework\`

---

## 文档索引

### 1. [基础设施层构建执行方案](./基础设施层构建执行方案.md)
完整的 6 个 Phase 基础设施构建计划，覆盖 INFRA-01 到 INFRA-08：
- Phase 0: 项目骨架 + 错误模型
- Phase 1A-1D: ObjectPool / ThreadPool / ResourceManager / DiagnosticSink（并行）
- Phase 2A-2C: MemoryPool / Logger / Hashing（部分并行）
- Phase 3: Cache + Fingerprint
- Phase 4: DagExecutor Runtime 集成

### 2. [M0-M20模块依赖分析与构建优先级](./M0-M20模块依赖分析与构建优先级.md)
21 个模块的完整依赖拓扑、Sprint 规划、三角依赖（M06/M10/M11）解决方案，以及两个独立并行轨道（领域层 vs 基础设施层）。

### 3. [第三方库选型分析](./第三方库选型分析.md)
基础设施层只需要 **3 个第三方库**（CMake/Catch2/nlohmann/json）+ **1 个推荐库**（xxHash）。其余全部用 C++20 标准库实现。

---

## 备份

- [backup_2026-06-13/](./backup_2026-06-13/) — 2026-06-13 导出快照

---

## 关键数字

| 指标 | 数值 |
|------|------|
| 基础设施 Phase | 6 个 |
| INFRA 任务 | 8 个 |
| M0-M20 模块 | 21 个 |
| 里程碑 P0-P10 | 11 个 |
| 第三方库 | 3-4 个 |
| 总人天（串行） | 30-42d |
| 总人天（3 人并行） | 6-8 周 |
| 总人天（5 Agent） | 3-4 周 |
| 测试覆盖率目标 | 95%（核心模块） |
