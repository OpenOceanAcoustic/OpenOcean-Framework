# OpenOcean Framework 当前状态

## 当前任务与结论

通用蓝图基础设施仍处于 **Implementing**；2026-09-16 性能审计的 P01—P10 已实施并完成
受影响范围的聚焦验证，但整个 Framework 未达到 Production Closed。
产品 0.0.2-alpha.1；集成分支 feat/structured-interfaces，HEAD f30770e8 之外存在保留的工作树改动。
独立 worktree 的实现提交通过 patch 集成，因此 HEAD 不能单独代表当前源码。
Domain-Marine、模型算法和插件市场暂停；不改物理参数，不删除历史来缓解资源问题。

## 架构与语义

保留 Core／Service／Studio／Distribution 和 12 个 C++ 模块，模块归属由
`cpp/modules/modules.json` 与各模块清单约束。Foundation、Contracts、Identity、Storage、
Observability、Project、Compiler、Process、Runtime、Plugin Package、Plugin Execution、Application。

资产快照 → 精确依赖解析 → 数据／控制／调用图校验 → 分层程序 → Runner／调用帧 →
Payload／Artifact／State → Snapshot／Trace／Report。

即时数据 DAG 无环；控制流允许显式有界循环；嵌套调用允许复用、拒绝递归。
`PreparedLanguageProgram` 现在共享不可变 callable 运行计划、节点索引、按目标节点的入边索引和预编码固定载荷；
调用帧投影实例地址与局部状态，不再逐帧复制完整 ExecutionPlan，也不逐激活扫描全边集。

## 已有实现及当前证据

- 独立本地控制通道，普通响应背压不立即销毁控制连接。
- 幂等暂停/取消使用 volatile 回执策略，送达 Engine 前不等待普通磁盘回执；
  request identity、host generation 和未知结果对账仍保留；Host shutdown 仍是 durable mutation。
- 业务状态、通信健康、对账状态分离；未知修改不自动重放。
- 持久命令回执、原响应及大响应文件查询；身份、大小和摘要验证。
- 目录健康条目与诊断、部分编译完成缓存和累计预算。
- 编译准备按精确依赖闭包缓存共享不可变目录，无关包冲突不污染本次准备。
- Trace 热页按 device/volume + inode/file-id、大小、mtime 和期望摘要复用已验证结果；运行事件使用段范围、有界页
  和有界异步 writer。
- Service 兼容列表、游标列表和对账都使用显式有界元数据页及 lifecycle/id 索引；
  Studio 图转换建立精确模板索引。
- Project checkpoint v3 是指向链式内容寻址历史段的小锨点，一次保存仅写新增历史尾；
  v2 保持可读并在下次保存迁移。
- 64 callable／256 地址段边界及暂停恢复身份回归已补齐。
- 回收 join 失败保留线程句柄、准入与故障；有界自动重试和显式重试。
- 常规 Service cleanup 不再删除结果、场景与历史，拒绝旧候选及伪造 cache 标签。
  Service 暂不执行任何资源删除；Storage 租约回收及显式历史删除尚未接入。

最新实现与命令证据见
[基础设施实施记录](docs/framework/当前/后M20开发日志/2026-09-16_INFRASTRUCTURE_COMPLETION.md)。
本轮 P01—P10 的实施、测试结果、已知失败和未执行门禁见
[性能修复实施记录](docs/framework/当前/后M20开发日志/2026-09-16_PERFORMANCE_REMEDIATION_IMPLEMENTATION.md)。
原始 DAG／Hybrid 聚焦审计见
[功能与稳定性审计](docs/framework/当前/后M20开发日志/2026-09-16_GLOBAL_CAPABILITY_STABILITY_AUDIT.md)，
其中 GA 深度及恢复夹具的失败已由后续独立证据修复，原记录保留。

## 尚未关闭的工作包

| 包 | 未完成部分 |
|---|---|
| W1 / SA01 | 最终关闭流程、更多回调与登记失败注入；当前 reaper 保护不覆盖所有关闭故障 |
| W2 / SA05 | volatile 回执已用于幂等暂停/取消；更广泛控制与 Snapshot 依赖、重启对账和故障注入仍需收口 |
| W3 / SA03 | Python 文件提前 release、父事务租约、根提交清单、崩溃回收及 checkpoint 引用 |
| W4 / SA02、SA04 | 持久运行账本、重启未知占槽、暂停准入、人工决策审计、事件附件和全引擎待提交预算 |
| W5 / SA06 | 轻量调用帧和闭包解析复用已落地；完整根图／项目／插件累计预算及规模认证仍需收口 |
| W6 / SA07 | 运行闭包局部编译目录与无关冲突隔离已落地；Studio 目录诊断、预算和大目录压力仍需收口 |
| W7 / SA08 | 稳定有界事件游标、事件段索引和 Trace 不可变热缓存已落地；查询内存预算、冷读磁盘偏移索引和排他历史删除仍需收口 |

GA01／GA02 已有修复与聚焦证据；SA01—SA08 不得标记全部关闭。

## 验证规则与演示

本轮实际执行了受影响 C++ 目标构建、聚焦 C++/Service/Studio 回归、Studio 生产构建、
OpenAPI 锁、模块和结构化接口门禁。没有执行全量测试、模型求解、真实浏览器产品 E2E、
压力、长时、sanitizer、覆盖率或跨平台生产认证。
通过结果按实现批次记录，不能再笼统标记“全部测试未运行”，也不能宣称长期稳定。

前端 50002；后端仅本地 8765。进程与备份信息位于 `build/demo-50002/services.json`。
运行中进程不会自动加载新原生二进制；替换前检查活动、暂停、未知占用并备份 workspace。

## 规则与历史索引

- 长期规则：[根 AGENTS](AGENTS.md)、[文档规则](docs/framework/AGENTS.md)。
- [协议与存储 ADR](docs/framework/当前/后M20开发日志/2026-09-16_SA_PROTOCOL_STORAGE_ADR.md)。
- [结构化兼容说明](docs/framework/当前/后M20开发日志/2026-09-14_STRUCTURED_COMPATIBILITY.md)。
- [性能修复账本](audit/backend-performance-remediation.json)、[SA 账本](audit/sa-remediation-2026-09-16.json)。
- [原状态全文快照](docs/framework/当前/后M20开发日志/2026-09-16_PRE_OWNERSHIP_CONTEXT.md)仅用于追溯。
