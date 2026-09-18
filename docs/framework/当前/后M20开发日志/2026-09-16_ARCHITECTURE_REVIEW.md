# 当前通用蓝图架构审计（2026-09-16）

结论：存在严重的故障隔离、资源提交及状态对账缺陷；没有证据要求推翻单仓、四层职责和 12 个 C++ 模块。
优先修复生命周期和故障边界，继续拆文件不能替代这些修复。本次是审计，不修改产品实现。

范围为当前未提交 Framework 工作树（HEAD `f30770e8f5904d3e8f7878d38a1db4ef4263826f`），
不把 HEAD 当作全部审计源码。Domain-Marine 增量仍暂停。P1 表示应优先修复的可用性/正确性问题，
不表示已发生线上事故；P2 表示规模与维护风险。没有确认无条件数据串写或必现的错误物理结果。

## P1：SA01 — AppHost 命令线程没有完整异常边界（本次新增，隔离复现）

位置：`cpp/tools/openocean_app_host/command_scheduler.cpp:53`；
`cpp/tools/openocean_app_host/run_interactive.cpp:136`、`:12`。

`work.execute()` 在工作线程内直接调用，没有顶层 catch 或退出计数保护。
业务分派的 try/catch 只覆盖 execute_command；随后 timing 编码、response.dump() 和输出都在保护外。
响应编码发生异常时会逃逸 std::thread 入口，触发 std::terminate，影响同一个 AppHost 的全部会话和运行。

用独立调度器提交包含非法 UTF-8 字节的 JSON 响应编码任务，安装只将 terminate 转为退出码 77 的处理器。
实际退出码 77，确认异常越过线程边界。复现使用真实 CommandScheduler 与 nlohmann/json，
没有启动产品 AppHost，没有声称外部请求可以直接注入这段字节，也不是生产崩溃复现。

修复边界：整个任务（含响应编码/发布）统一捕获、RAII 释放调度登记；错误响应本身也有有限回退，
无法安全继续时走可诊断的受控宿主关闭。不能只扩大业务分派内部的 catch。

## P1：SA02 — 观察失败被提升为业务终态，破坏对账（本次新增，状态机复现）

位置：`service/openocean_service/services/engine/runs.py:252`、`:263`、`:299`、`:228`。

提交失联后先保存 reconciling 是正确的；但后续一次带 app_host 字段的观察错误会把它改成 failed，
清除会话 active_run_id。之后 get_run 对 failed 直接返回，不再查询后端。
这把通信健康、业务终态和对账状态混成一个 lifecycle。后端结果即使后来可读取，也无法通过通常轮询纠正。

隔离复现：建立 reconciling 记录；Mock 通道返回 ProcessFailed；随后 Mock 恢复并提供 completed。
观察结果为 `failed → failed`、会话绑定为空、恢复后的查询次数为 0。
该复现证明 Service 状态机行为，不证明现实宿主已完成某次工作；reconciliation_required 标志虽保留，
但没有恢复通常查询或约束后续会话准入的完整流程。不得声称已自动重放，当前并没有自动重放。

修复边界：业务状态、通信状态和对账状态分离；未确认终态保留关联/准入约束，
通过 run_id、request_id、host generation 和持久结果对账。只有确认结果或显式恢复决策才能结束不确定状态。

## P1：SA03 — 文件 Artifact 提交早于外层事务（已知缺口，再次确认）

位置：`cpp/src/python/python_worker.cpp:498`；`cpp/src/runtime/node_activation_engine.cpp:484`、`:507`；
`cpp/src/runtime/blueprint_language_runtime.cpp:536`；`cpp/src/runtime/run_context.cpp:337`。

Python 子进程成功且 DataRef 验证通过后立即 invocation.release()。
此时外层输出验证、调试边界、取消检查和调用帧提交尚未全部成功。
外层失败只回滚内存数据，没有接管和清理已经 release 的目录。
重复失败嵌套调用可能积累未提交文件，破坏“失败输出不发布/资源有所有者”的契约。

这是框架暂存产物的事务问题，不是要求自动回滚插件在任意外部系统里的副作用。
既有字节输出回滚测试不能证明磁盘文件回收。需要同一产物租约经历暂存、父帧接管、
成功发布或失败清理；暂停 checkpoint/历史引用必须显式持有租约，不能直接一律删目录。

## P1：SA04 — 单次持久化故障永久扩大为引擎不可准入（恢复能力缺口）

位置：`cpp/src/app/engine/execution.cpp:823`、`:831`、`:599`、`:871`；
`cpp/src/app/engine/run_history.cpp:179`、`:195`。

事件或历史写入失败会设置引擎级 cleanup_fault；所有新运行随后拒绝，正常完成记录的回收也受全局标志限制。
RunEventJournal.failure_ 为粘滞失败，文件系统恢复不使它重新提交；当前未找到同一引擎内的受控恢复/对账入口。
代码给出的操作建议是对账后重建 Engine。其安全拒绝策略合理，缺陷在于恢复机制和故障作用域不足。

例如临时 I/O 故障或单个超大事件被拒绝，都可能从某一运行扩大为整台服务停止接收工作。
不能简单清掉标志继续运行；需要区分运行级隔离与存储系统级故障，保留诊断/资源/准入所有权，
完成修复验证及持久化对账后再解除限制。此路径有静态代码证据，本次没有制造真实磁盘故障。

## P1：SA05 — 控制队列独立，响应出口仍共享阻塞通道（条件性可用性风险）

位置：`cpp/tools/openocean_app_host/run_interactive.cpp:10`、`:14`、`:143`；
`service/openocean_service/adapters/multiplex_channel.py:105`。

取消/暂停有预留调度线程，但与大型普通响应共用 output_mutex 和同步 stdout flush。
Service 消费停顿或管道背压时，正在写普通响应的线程可阻塞其他发布者；控制回执不能获得独立传输能力。
native 先整体 dump，没有对应的出站字节预留；Service 超响应缓存上限会使整个通道失败。
所以“独立控制队列”尚不等于端到端控制隔离，单个大观察结果也可能影响其他运行的可观察性。

本次没有测量实际取消延迟，也没有断言本机正常使用时必定卡死。
需要有界响应发布/流式分页、写入 deadline 与错误清理；若要求严格取消通道独立，应设计独立控制出口，
而不是允许两个线程向同一 NDJSON 字节流交错写入。

## P2：SA06 — 嵌套定义与实例尚未在成本上分离（已知缺口，再次确认）

位置：`cpp/src/runtime/blueprint_language_runtime.cpp:738`、`:849`；
`cpp/src/plugin/runtime_resolver.cpp:647`、`:683`；`cpp/src/app/engine/prepare_composites.cpp:93`。

运行帧保存 callable 指针，同时复制全部 nodes、edges、拓扑序和 control_flow，再逐项重写实例 ID。
构建时也按每个嵌套引用递归编译，在合并时才去重，相同子定义的复用不能消除先前编译成本。
编译资源限制尚未对所有外部包合并后的 IR 统一累计；准备期已有共享 deadline，不能说完全没有超时保护。

小图可能正常；复用多、嵌套深时，定义数量、调用次数和帧内存相互放大。
应由不可变编译单元共享定义，帧只保存执行位置/局部值/实例地址；准备期共享按精确身份缓存的编译闭包和预算。
保留旧 checkpoint 地址编码，不机械删除 ID 投影。尚无规模性能测量，不推算具体内存峰值。

## P2：SA07 — 全局目录参与局部编辑/编译，故障隔离范围过大

位置：`cpp/src/plugin/package_catalog.cpp:92`、`:115`；`cpp/src/app/engine/prepare_catalog.cpp:58`。

冷目录遍历并验证全部已安装包，任意包错误即使 snapshot 失败；compile catalog 依赖同一全局快照。
因此某个当前蓝图未使用的包损坏，可以阻塞该蓝图的准备和相关编辑描述读取。
热查询仍读 registry。统一描述源合理，但发现全库、展示错误条目与验证本次执行闭包应是不同能力。

应允许目录展示隔离的坏包诊断，只对本次蓝图精确闭包施加运行必需拒绝；不能通过忽略已引用损坏包绕过完整性。

## P2：SA08 — “完整保留历史”尚未配齐按需读取和临时预算

位置：`cpp/src/app/engine/run_history.cpp:233`、`:254`；`cpp/src/trace/trace_archive.cpp:28`；
`cpp/src/app/engine/execution.cpp:874`。

历史事件读取从日志起点验证，所有 after 之后的事件进入结果集合，没有页大小限制；
Trace 即使只要一页也完整读文件并计算摘要，热缓存限制不限制全部查询临时内存。
retired_run_ids/used_debug_ids 等摘要集合仍持续增长。完整保留磁盘历史是需求，全部驻留/扫描不是需求。

需要历史页游标、磁盘偏移索引、可重建热缓存和并发查询预算。不能通过删除历史或去掉摘要验证换性能。
本次没有长时压力或历史规模测试，因此不声称已证明持续 RSS 失控。

## 可以保留的架构基础

- 12 模块所有权/依赖门禁本次检查为 0 违规；该结论只覆盖声明及静态引用检查。
- Runtime 模块依赖 Foundation/Contracts/Identity/Storage/Observability，产品组装在 Application。
- PreparedRun::execute 继续调用统一 Runner，消费 const 预编译请求；不在执行期重新编译编辑图。
- 明确区分数据/控制/调用图，调用栈有深度与递归拒绝；不能因本次缺陷而改成“所有图都必须是 DAG”。
- 进程适配与平台管理继续分离；本次问题不能通过把模型搬进宿主进程解决。

## 证据与建议顺序

本次执行：模块门禁、一个独立 C++ 调度/编码复现、一个使用临时状态目录和 Mock 通道的 Service 状态机复现。
未执行全量测试、压力测试、浏览器 E2E、模型程序或 Windows 验收，未重启线上演示。
上次 44 C++/35 Service 通过不是这两个反例已修复的证明；它们揭示了之前覆盖未包含的边界。

本机复现源码、编译日志、结果位于 `build/architecture-audit-20260916/`。
`audit/architecture-review-2026-09-16.json` 记录源码位置和摘要，便于针对当前工作树复核。

建议先修 SA01/SA02/SA03，补齐针对性故障回归；接着做 SA04/SA05 的恢复及控制出口；
再共同处理 SA06/SA07 的不可变编译闭包和 SA08 的索引。无需再次大规模改仓库或改层级命名。
