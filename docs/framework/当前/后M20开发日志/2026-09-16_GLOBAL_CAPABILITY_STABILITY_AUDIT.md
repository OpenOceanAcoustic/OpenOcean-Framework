# 通用蓝图功能与稳定性复核

日期：2026-09-16。状态：存在未关闭缺陷；不认证生产稳定。
范围：12 个模块的职责边界、Compiler/Runtime/嵌套执行、Application/Process/Service 控制与持久化、Studio 消费能力。
采用关键路径源码复核及明确选定的小范围回归，不声称逐行穷尽审计。Domain-Marine 与模型未修改、未求解。

## 功能事实

- 单仓 Core/Service/Studio/Distribution 和 12 个 C++ 模块；有模块所有权与依赖门禁。
- Blueprint 编辑、端口/连接、参数、资产/revision、项目事务、撤销重做与恢复接口。
- 数据 DAG 的拓扑调度、就绪节点并行、输入/映射/激活契约、缓存、取消和失败传播。
- Hybrid 控制入口、条件分支、Sequence、ForEach/While、Break/Continue、Phi、显式失败出口。
- 编译器检查非结构化控制环、循环归属、条件类型和路径值可用性。
- 可调用蓝图/复合插件、显式 continuation、实例状态、输出提交、checkpoint 和调试接口。
- Python/Command/协议 worker、插件包构建安装与检查、C++/Python SDK；独立控制通道和运行对账。
- Snapshot/报告/Trace、故障查询与原历史提交重试；默认资源策略 4 runs/8 workers/512 MiB shared Artifact。

以上是已有能力，不代表所有组合、平台和故障场景已通过。4 个运行真实重叠、长期资源稳态、Windows 认证没有本次证据。
通用 Fork/Join 语言、完整插件市场、文件产物事务及完整历史索引不属于已完成交付。

## 本次新核验

当前源码构建：`build/sa-remediation-evidence/audit-runtime-configure.log` 与 `audit-runtime-build.log`，通过。
选定用例和实际命令：`audit-runtime-tests.json`；没有运行整个 CTest 或整个 Runtime 测试集。

| 范围 | 原始当前源码结果 | 覆盖 |
| --- | --- | --- |
| DAG | 5/5，27 断言通过 | 顺序、并行、失败、取消、失败/取消不发布输出 |
| Hybrid 执行 | 6/6，34 断言通过 | 分支、Sequence、未处理失败、ForEach、While、Phi |
| 控制流编译 | 6/6，15 断言通过 | 非法环、错误 Break、分支值可用性、序列化校验、条件类型 |
| 嵌套 Runtime | 4/6；40/42 断言通过 | 实例隔离、失败回滚、提交前取消、恢复后失败不发布；另有两处失败 |

原始总计 23 个用例，21 通过、2 失败。不能写成“全部通过”。
这里只为失败断言补充 INFO 诊断，未降低或改写断言。

### GA01：深度契约不一致（确认，P2）

64 个 callable 的合法线性调用在到达预期结果前被拒绝，消息为：
`ContextAddress exceeds the maximum hierarchy depth`。

- Runtime 允许 64 个活动调用：`cpp/src/runtime/blueprint_language_runtime.cpp` make_frame。
- ContextAddress 全部路径段上限为 64：`cpp/include/openocean/runtime/execution_context.hpp:41`。
- 地址同时包含 root 和 call frame 段，`child_instance` 每次增加一段。

这不是无限递归或宿主崩溃，而是准备/运行对可接受深度的定义不一致。不得把用例深度调低来宣称修复。
证据：`audit-language-failure-details.log`。原用例在成功断言处停止，后半段递归拒绝断言未被执行。

### GA02：暂停恢复夹具身份过时（确认，测试缺陷）

原用例失败原因是 `callable node contract identity is incomplete`，不是已证实的暂停恢复损坏。
夹具 leaf 节点没有 plugin_id；semantic_identity.v3 明确要求该身份。
隔离探针只给 leaf 节点补齐 plugin_id，原暂停/恢复 11 个断言通过。
探针已撤回，原用例仍保留失败事实。应修复夹具，并另保留身份缺失必须拒绝的负向测试。
证据：`audit-checkpoint-fixture-probe.patch` / `audit-checkpoint-fixture-probe.log`。

## 未关闭问题（按影响优先）

| 优先级 | 问题 | 当前证据/位置 | 后果 |
| --- | --- | --- | --- |
| P1 | SA03 文件产物早于外层事务解除管理 | python_worker.cpp:498，invocation.release() | 父帧失败/取消后暂存文件缺乏统一回收与持久归属，文件与逻辑提交不一致 |
| P1 | SA05 控制动作依赖健康的回执存储 | run_interactive.cpp:140；command_receipts.cpp:26 | claim/executing 写失败会先于取消/暂停动作抛错；独立 socket 没有消除该依赖 |
| P1 | SA02 跨重启/跨会话准入及人工对账不完整 | services/engine/runs.py:37；history_index.py blocking_run | 单会话有保护，但缺少完整全局未知运行预留恢复；证据不足的运行无法安全释放占用 |
| P1 | SA04 故障记录仅在内存，超大事件未附件化 | run_faults.hpp；run_history.cpp:183 | 重启后故障恢复不完整；超限事件产生不完整历史，不能恢复完整事件事实 |
| P1 | 清理与历史保留规则不完整 | services/ops_service.py:137、193 | 显式 cleanup/apply 仍可按保留期删除终态结果；检查与删除间无统一资源租约，有竞态风险。未发现因此自动后台删除的证据 |
| P2 | SA06 每帧复制并改写 IR；GA01 深度边界不一致 | blueprint_language_runtime.cpp:849 | 深层/重复实例的额外成本，以及应支持的深度被拒绝 |
| P2 | SA07 编译目录仍聚合全库 schema | prepare_catalog.cpp:109 | 未引用包的语义冲突仍可能影响局部图；坏包目录可展示不等于执行闭包完全隔离 |
| P2 | SA08 历史/Trace 查询仍有全量读取 | run_history.cpp:271；trace_archive.cpp:28 | 大历史查询带来 I/O 和临时内存放大；Trace 热缓存仍先读整文件算摘要 |

还需完成：完整原响应回执读取、根图与复合闭包共享分析预算、精确解析缓存、历史稳定游标/旁路索引、查询临时预算、最终关闭的极端异常注入。
旧报告中的“命令异常直接逃逸”和“通信失败直接写业务 failed”已有修复及回归，不应继续描述为原样存在。

## 结论

架构骨架可保留。基础 DAG 和核心控制语义有本次聚焦通过证据；普通内存输出的失败/取消隔离已有支撑。
复杂嵌套、文件输出、崩溃恢复和长期历史场景尚不能标记稳定。控制图支持结构化循环，不应被改成全图 DAG。

全局清单仍以 `audit/sa-remediation-2026-09-16.json` 的 partial/pending 为准，并新增本次 GA01/GA02。
CONTEXT 前部仍有旧“所有测试未运行”等陈述，与后部新增证据并存，后续应整理为单一当前状态索引。
本次没有性能基准、覆盖率、Windows、E2E 或长期验收结果；之前的构建/43 个 Service 用例不能替代本次 DAG/控制语义证据。
