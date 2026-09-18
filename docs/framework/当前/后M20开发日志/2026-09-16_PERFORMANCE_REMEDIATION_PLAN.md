# OpenOcean Framework 性能缺陷修复规格与实施计划

日期：2026-09-16
状态：P01—P10 已实施并完成聚焦验证；生产认证未完成
基线：当前工作树；不是仅以 `f30770e8` 提交为准
来源：2026-09-16 源码审计 P01—P10

## Problem Statement

OpenOcean Framework 已经具备有界队列、目录快照、编译预算、缓存容量、运行历史、
Trace 热缓存和项目 checkpoint 等性能基础设施，但当前工作树仍存在十个可定位的重复工作
或同步阻塞点：控制动作执行前等待磁盘回执、Trace 热查询重复读取完整文件、归档事件从
首段扫描且没有页大小、嵌套调用复制执行计划、编译目录覆盖无关插件并在热路径复制、项目
checkpoint 全量重写历史、旧运行列表读取全部 JSON、历史状态筛选缺少匹配索引、Studio
节点转换重复线性查模板，以及运行事件在计算线程同步刷盘。

这些问题在小规模功能测试中不一定表现为错误，但随着 Trace、事件、插件、项目历史、运行
记录或蓝图节点数量增长，会放大控制延迟、I/O、内存分配和锁等待。修复不能牺牲命令不重放、
历史完整性、Trace 完整性、运行身份、恢复语义、领域数值精度或资源归属。

## Solution

保留现有产品入口和存储事实，逐项把无关规模从热路径移除：

1. Service 的运行列表和对账候选从可重建元数据索引读取，生命周期分页使用匹配索引。
2. Studio 在一次图转换内建立节点模板索引，每个节点只解析一次模板。
3. Trace Archive 以已验证的不可变发布身份复用解码结果；热查询不再读取完整文件。
4. 运行事件归档写入稳定的段元数据和序号范围，读取提供有界页；事件刷盘由运行拥有的有界
   writer 完成，终态发布等待已接收事件持久化。
5. 控制命令采用明确的 volatile/durable 回执策略；幂等控制信号不在送达 Engine 前等待
   durable receipt，同时保持未知修改不重放。
6. 编译目录按精确依赖闭包缓存共享不可变视图，热命中只取得共享所有权。
7. 嵌套调用帧引用不可变 CompiledCallable，用帧地址投影节点身份，避免复制并改写完整计划。
8. Project checkpoint 引用不可变历史段和有限尾部，项目打开从恢复锚点直接定位尾日志。
9. 最后执行跨模块契约、构建和聚焦回归，更新当前事实源；没有运行的压力、跨平台或模型门禁
   继续明确标为未验证。

## User Stories

1. 作为正在取消运行的用户，我希望取消信号不等待普通磁盘回执，这样慢盘不会阻塞控制响应。
2. 作为正在暂停运行的用户，我希望暂停仍保持协作式 checkpoint 语义，不因性能优化变成强制挂起。
3. 作为运维人员，我希望命令超时后仍能区分最后确认状态、通信健康和需要对账的未知状态。
4. 作为运维人员，我希望任何可能产生副作用的命令都不会因超时、断线或重启自动重放。
5. 作为 Trace 查看者，我希望翻页查询已发布 Trace 时成本接近当前页，而不是每页重新读取整个文件。
6. 作为 Trace 查看者，我希望文件身份或摘要不匹配时仍得到结构化损坏错误。
7. 作为运行观察者，我希望历史事件接口返回有界页面和稳定游标，避免一个请求组装全部事件。
8. 作为运行观察者，我希望请求最新游标后的空页时不读取早期事件段。
9. 作为调试人员，我希望节点、事件名和 channel 过滤继续保持序号顺序与分页语义。
10. 作为框架用户，我希望运行终态只有在已接收事件成功持久化后才能发布为完整历史。
11. 作为框架用户，我希望事件存储故障继续保留运行和资源归属，不伪装成完整成功。
12. 作为复合蓝图作者，我希望重复调用同一 callable 时复用已编译程序，而不是每次复制完整 IR。
13. 作为调试人员，我希望调用帧优化后节点身份、调用路径、断点和 watch 仍指向正确实例。
14. 作为恢复运行的用户，我希望暂停恢复继续验证同一个程序、帧和状态身份。
15. 作为插件用户，我希望只使用一个插件的工作流不因安装很多无关插件而重复构建全局编译目录。
16. 作为插件作者，我希望相关闭包内的 schema/type 冲突仍被拒绝，无关闭包不污染准备结果。
17. 作为项目作者，我希望长期编辑历史不会使每次 checkpoint 都重新序列化全部历史摘要。
18. 作为项目作者，我希望 checkpoint 损坏回退仍验证摘要链，并保留原始 journal 供修复。
19. 作为 Service 运维人员，我希望按 lifecycle 查看运行时只读取所需元数据页面。
20. 作为 Service 运维人员，我希望对账扫描使用明确 admission/reconciliation 条件而不解码所有结果。
21. 作为 Studio 用户，我希望大图转换按节点和模板数量线性增长，不因模板目录扩大而平方放大。
22. 作为 Studio 用户，我希望模板索引优化不改变节点、端口、字段 edge 或 socket handle 语义。
23. 作为 SDK/插件作者，我希望这些性能修复不改变领域 payload、单位、坐标、采样或数值精度。
24. 作为发布负责人，我希望测试、编译、性能测量和生产认证继续作为不同证据报告。

## Implementation Decisions

- 测试 seam 使用现有公共接口：Engine/AppHost 控制命令、Trace Archive 查询、Engine 事件查询、
  Project Workspace checkpoint、Service 运维运行列表和 Studio 图转换。不为测试暴露内部容器。
- 回执策略是命令语义的一部分。durable mutation 保留 claim/digest/generation/receipt；幂等控制命令
  使用 volatile policy，但仍携带 request identity 和 host generation，调用方不得自动重放未知请求。
- 已发布 Trace 在进程内按 path、expected digest 和文件身份缓存。首次读取完成内容校验；热命中只做
  有界身份检查。身份变化或 expected digest 变化必须重新读取并校验。
- 归档事件使用稳定序号范围定位段；公共查询增加 limit、next cursor 和 exhausted 语义。兼容入口使用
  保守默认上限，不再返回无界尾部。
- 事件 writer 是 RunHistory 内的深模块：调用者只提交有序事件、flush/finalize/recover，不学习线程、
  批大小或文件发布细节。队列按记录数和字节有界，不能丢审计关键事件。
- 编译目录和 compiled callable 均为不可变共享对象。运行帧只保存实例地址、局部执行状态和对共享
  程序的引用；不得读取可变 authoring registry。
- Project 历史段与资产快照相同，使用内容摘要和恢复锚点引用。压缩或分段不能删除原 journal、undo/
  redo 事实或已发布历史。
- Service SQLite 索引是可重建加速数据，JSON 运行记录仍是事实源。索引损坏可以重建，不能修改记录。
- Studio 模板索引在转换调用内或按不可变目录代际复用；索引 key 是稳定的插件 id、版本和 manifest
  node id，不能使用显示名。
- 所有容量、页大小、队列和内存限制由既有 PerformancePolicy 或有界公开参数决定；不新增隐藏的
  无界缓存。

## Testing Decisions

好的测试通过公共接口验证可观察行为和工作量上界，不断言私有 map、mutex 或线程实现。每个票据
采用一个 tracer-bullet 红绿循环，先运行并记录会失败的紧反馈，再做最小实现。

- 控制 seam：AppHost 交互命令在回执目录不可写或 fsync 受阻时，pause/cancel 仍送达 Engine；普通
  mutation 仍拒绝无 durable claim 执行。
- Trace seam：同一 immutable identity 第二次查询不重新读取 payload；文件身份变化、摘要不匹配和
  页过滤仍失败或返回正确页。
- 事件 seam：末尾空页不读早期段；limit、next cursor、过滤、损坏段、活动/归档切换和 writer 故障
  都通过 Engine/AppHost 接口验证。
- Project seam：大量历史下 checkpoint 只写新增历史段；重开直接读锚点尾部，损坏锚点按现有恢复
  规则回退。
- Service seam：`/ops/runs` 与分页入口结果兼容，筛选空状态时不读取无关 JSON；SQLite 查询计划使用
  lifecycle/id 索引。
- Studio seam：`graphToReactFlow` 的输出与既有 fixture 相同；测试使用有计数的模板集合证明查找次数
  为 O(T+N)，并先解决当前 socket handle 预期与实现的契约不一致。
- 编译和调用 seam：大闭包/重复调用 fixture 统计解析、复制或分配次数，同时验证诊断、快照身份、
  暂停恢复和嵌套失败。
- 每个模块先运行单测试目标，再运行受影响组件门禁；最终才执行允许范围内的聚焦集成门禁。没有执行
  的全量、压力、浏览器 E2E、模型和跨平台门禁在记录中逐项列出。

## Ticket Graph

| 票据 | 交付 | 阻塞 |
|---|---|---|
| 01 | Service 历史元数据查询与 lifecycle 索引（P07/P08） | 无 |
| 02 | Studio 模板索引与 socket handle 契约收口（P09） | 无 |
| 03 | Trace Archive immutable identity 热查询（P02） | 无 |
| 04 | 有界事件页、段索引和有界异步 journal writer（P03/P10） | 无 |
| 05 | volatile 控制回执策略（P01） | 无 |
| 06 | 共享闭包编译目录（P05） | 无 |
| 07 | 不可变 callable 与轻量调用帧（P04） | 06 |
| 08 | 分段项目历史 checkpoint（P06） | 无 |
| 09 | 集成验证、事实源与审计账本收口 | 01—08 |

票据 01、02、03、05 是最小且最快的先行 tracer bullets。票据 04、06、08 改变持久化或准备期
实现但保留兼容读；票据 07 在 06 提供共享不可变目录后再落地，避免两套共享身份模型。

## Out of Scope

- 不修改 Domain-Marine、Bellhop、Field-Core 或其他模型求解器。
- 不改变任何声学物理字段、单位、坐标、采样网格、有效掩码或 float64 精度。
- 不通过删除历史、结果、作者资产、撤销记录或诊断降低存储成本。
- 不把进程隔离替换为嵌入式 Python、DLL 热卸载或第二条 Runtime 路径。
- 不在本轮承诺生产 P95/P99、长时稳定、Windows/macOS 认证或完整模型 E2E；这些需要最终固定提交和
  对应环境。
- 三项审计待测风险 R01—R03 只有在本轮测量证明为瓶颈后才转为修复，不把风险自动写成缺陷事实。

## Further Notes

- 当前工作树有大量用户保留的未提交实现。每个票据都在当前状态增量修改，不 reset、不覆盖、不把
  HEAD 当作唯一基线。
- 这些修复影响通用框架基础设施，对被动声纳链路的角色是执行、存储与观察适配层；公共契约 round-
  trip、capability、单位、坐标、采样、cache fingerprint 与 snapshot provenance 必须保持。
- 完成一个票据只表示该 tracer bullet 的实现和聚焦验证完成；票据 09 之前不声称 Integrated 或
  Production Closed。

## Implementation Results

P01—P10 均已在当前工作树实施。具体结果和源码证据见
[性能修复实施记录](2026-09-16_PERFORMANCE_REMEDIATION_IMPLEMENTATION.md)，机器可读状态见
`audit/backend-performance-remediation.json`。本计划中的九个票据状态如下：

| 票据 | 状态 | 实施结果 |
|---|---|---|
| 01 | 完成 | Service 元数据页和 lifecycle/id 索引，对账不再先解码全部运行 JSON |
| 02 | 完成 | Studio 单次转换建立稳定模板索引，并保持节点、边和 handle 语义 |
| 03 | 完成 | Trace 按不可变文件身份和期望摘要复用已验证解码结果 |
| 04 | 完成 | Engine、AppHost、Service、Studio 使用有界事件页；段范围定位与有界异步 writer 落地 |
| 05 | 完成 | 幂等暂停/取消使用 volatile 回执策略，保留 request identity、generation 和未知结果对账 |
| 06 | 完成 | 编译准备按精确依赖闭包缓存共享不可变目录 |
| 07 | 完成 | 共享不可变 callable、节点索引和预编码固定载荷，调用帧不再复制完整计划 |
| 08 | 完成 | Project checkpoint v3 使用小锨点和内容寻址历史段，v2 兼容读并于下次保存迁移 |
| 09 | 完成 | 受影响构建、聚焦回归、模块/结构化接口门禁、OpenAPI 锁和当前事实文档收口 |

“完成”只指本次明确的 P01—P10 实施与聚焦验证范围。未执行全量 CTest/
pytest/Vitest、真实浏览器产品 E2E、压力、长时、sanitizer、覆盖率、模型求解和跨平台认证，
因此不标记 Production Closed。
