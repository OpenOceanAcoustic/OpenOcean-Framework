# SDK、DAG 与 Trace 职责拆分及静态审计

状态：Implementing。测试执行按本轮用户要求暂缓；不是 Verified 或 Production Closed。
基线：`c816af0`；职责拆分提交 `77b2e24`；稳定性修复提交 `a1645cd`。

## 所有权与接口

- Plugin Package 保留 SDK 公开接口；声明/构建器、包规格编解码、校验、代码生成、普通包构建、复合依赖构建、归档、文件身份与写入、包检查、安装及示例各自拥有实现单元。跨单元接口在模块私有头中，Runtime 示例继续归 Application。
- Runtime 中 DAGExecutor 保留调度编排，独立实现负责节点缓存编码和身份、输入绑定、声明式映射、激活诊断、executor 注册及 Snapshot 会话。Snapshot 会话独占 builder、原事件接收器和恢复记录，使用私有实现隐藏状态。
- Observability 中 Recorder 独占记录队列、锁和计数；Codec 负责事件校验与格式编解码；Storage 负责有界读取和原子持久化；Query 只读取已解码事件。
- 公共 C++ 接口、APKG 和 Trace 格式、缓存身份和执行语义保持兼容。新增内部头具有唯一模块归属；只包含实际领域依赖，未引入 `.cpp` 包含、公共巨型 Context 或新的运行路径。
- 属于通用基础设施，不新增或改变任何水声 SL/TL/NL/Receiver 物理量。schema、单位、能力声明、映射、来源与身份计算逻辑沿用现有实现。

## 静态确认与处理

| 编号 | 严重性与触发条件 | 处理及验证状态 |
| --- | --- | --- |
| SDK-D01 | 高：固定 `target.tmp` 可覆盖其他写入者的临时文件；提交失败时删除旧目标再重命名存在丢失窗口 | SDK 文件写入复用 AtomicFileWriter，独占随机临时文件，保留原子替换；返回写入/发布阶段与回收错误。新增固定临时文件哨兵回归，未运行 |
| SDK-D02 | 高：安装/卸载使用递归删除共享 `.staging`，可删除其他事务资源 | 只递归删除自身目录，共享父目录仅尝试非递归删除；新增保留其他事务文件回归，未运行 |
| SDK-D03 | 高：普通包安装可把不可读/损坏 registry 当空库覆盖 | 严格区分缺失、I/O 错误和格式损坏；拒绝后保留原文件。新增损坏 registry 回归，未运行 |
| SDK-D04 | 高：安装/卸载及复合包失败路径丢弃恢复操作的错误 | 相应事务恢复结果附加到原始错误并保留资源位置；复合身份冲突在开始发布前检查。部分故障注入仍待补充/执行，不声称所有清理出口已认证 |
| TRACE-D01 | 中：仅按读取前 file_size 检查，流内容随后增长可突破配置内存上限 | 实际读取按块计费，超过预算立即拒绝，并检查非 EOF 读取错误；新增精确上限、超限、空流、损坏流回归，未运行 |

## 明确保留的缺口

- 复合包仍按依赖顺序逐包发布，HotReload 与 store generation 逐步前进。完整闭包的崩溃原子性尚未实现；系统崩溃可能留下部分安装结果。文件原子写入不能代替整个闭包事务。
- SDK install/uninstall 已加入协作式 OS 写锁：Linux `flock`、Windows `LockFileEx`，竞争立即返回 `ResourceExhausted`；异常/进程退出由 RAII/OS 释放。锁文件保留，不能用文件存在性推断占用，也不能删除锁文件“解锁”。嵌套安装及回滚传递同一 guard，不递归获取锁。只读检查保持可用。
- 写锁只串行化遵循该协议的 SDK/CLI 写入者。运行中的 Engine 对插件文件的使用尚无跨进程读租约，因此外部 SDK 替换/卸载与 Engine 活动运行的互斥仍未完成；不能把写入串行化称为完整读写事务。
- 部分发布前回滚、最终临时资源删除仍未统一到可重试的所有者日志。generation 已在 HotReload 发布后的回退也需要专门的事务协议，不能把磁盘回滚等同于内存 generation 回退。
- Trace 的持久性规则保持 AtomicFileWriter 提交；标准 Trace 的既有磁盘性能不达标没有通过本次拆分被宣称消除。
- Runtime 只是职责提取，没有重写调度器、调用栈或状态提交算法。本轮静态审阅不能代替嵌套、取消、并发与恢复的运行验证。

## 编译与后续验收

独立 worktree：`/mnt/repo/ly/OOA_Framework/.worktrees/decouple-sdk-runtime`。
配置为 GCC 15 / Ninja / Debug / Werror，关闭测试构建自动发现；使用现有 yaml-cpp 安装前缀。

- 构建 `openocean_plugin_package`、`openocean_runtime`、`openocean_observability` 通过，包含实际依赖静态库。
- 独立小型 SDK/DAG/Trace 消费工程编译链接通过，不执行。对照基线模块 archive 的强符号，Runtime/Observability 无公开定义丢失；SDK 仅隐藏原先未在公共头声明的内部辅助函数。
- 修改的 SDK 和 Trace 回归翻译单元使用 `-fsyntax-only` 编译通过，不执行测试。
- `scripts/quality_gates/check_modules.py` 检查 12 个模块与新增私有头归属通过，0 违规。
- 仅格式化修改文件。证据日志位于本轮环境 `/tmp/decouple-final-build.log`、`/tmp/decouple-link.log`、`/tmp/decouple-test-syntax.log`；集成负责人归档固定候选提交的证据。

恢复运行验收后，需要重新执行 SDK/APKG、DAG 映射与缓存、嵌套 Snapshot、Trace 负向回归；历史测试通过数字不能作为此次重构的通过证据。

## SDK 写锁补充证据

新增未运行用例覆盖独立句柄竞争、失败竞争者不释放持有者、只读包检查、move/异常释放、Linux 子进程死亡后 OS 释放及完整嵌套安装失败后的回滚复用。Windows 子进程故障用例与平台执行证据仍待补充。

GCC 15/Werror Plugin Package 构建、SDK 安装/卸载独立消费工程链接、两个修改的回归翻译单元语法检查及模块检查通过；未执行任何测试。日志为 `/tmp/decouple-writer-lock-build.log`、`/tmp/decouple-store-lock-link.log` 和 `/tmp/decouple-store-lock-test-syntax.log`。完整闭包崩溃原子性仍保留为缺口。
