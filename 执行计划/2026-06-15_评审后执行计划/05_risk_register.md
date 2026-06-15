# 05 风险清单

| 风险编号 | 风险 | 等级 | 缓解 |
| --- | --- | --- | --- |
| R01 | 产品范围过大 | 高 | 先锁定可复现仿真 MVP |
| R02 | 参数统一做成巨型结构 | 高 | 标准核心 + 扩展字段 + Adapter |
| R03 | Schema/Manifest 不稳定 | 高 | P1 阶段人工评审 |
| R04 | PinType 过松或过紧 | 高 | 添加能力约束和转换节点 |
| R05 | Runtime 并发 bug | 高 | 确定性测试 + 状态机测试 |
| R06 | 缓存指纹漏字段 | 高 | 指纹审计测试 |
| R07 | RunSnapshot 信息不足 | 高 | 记录输入、插件、环境、缓存 |
| R08 | Python 包冲突 | 中 | 独立 Worker，不嵌入主进程 |
| R09 | UI 复制后端规则 | 中 | UI 消费 Schema/Compiler 诊断 |
| R10 | 热更新过早 | 高 | MVP 暂缓，先版本锁定 |

## 当前最高优先风险

1. Schema/Manifest 稳定性。
2. PinType 与能力系统。
3. Graph Compiler 诊断质量。
4. Runtime 状态机与失败传播。
5. Cache/RunSnapshot 正确性。

## 风险处理原则

- 高风险模块不允许只由 Agent 自主合并。
- 涉及 ABI、Schema、Cache、RunSnapshot 的变更必须有回归测试。
- 暂缓项不得混入 MVP。
