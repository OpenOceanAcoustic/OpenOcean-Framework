# SA01—SA08 修复实施记录

状态：Implementing。按用户批准的通用蓝图修复计划执行；Domain-Marine 暂缓。
只运行受影响的小范围回归、构建和静态门禁，不执行全量测试、模型、E2E 或压力验收。

## G0 接口与所有权

- 请求身份与宿主 generation 分离；回执包含请求摘要与接受/执行/完成/拒绝/未知状态。未知结果不重放。
- RunRecord 将 confirmed_lifecycle、connection_state、reconciliation_state、重试次数/时间及 observation_error 分开。
  旧不确定 failed 记录只读适配；首次写入先备份，再使用带版本的 envelope，避免旧程序静默覆盖新事实。
- 产物租约归属激活/帧事务；暂停 checkpoint 与持久结果持有引用。提交前先完成可能失败的资源预留。
- 编译上下文共享依赖闭包缓存、祖先集合与总预算；定义可复用，帧不复制完整 IR。
- 独立控制链仅本机 loopback，启动随机令牌与 generation 协商；平台 socket/pipe 由 Process 拥有。
- 目录、历史、故障索引均有独立所有者；登记锁不包含 I/O。故障状态不能依赖拥塞的响应队列发布。

## 隔离与当前进度

开始前的未提交代码通过独立 Git index 保存为快照，原分支及 staging 区未改。
八个工作包分别位于 workspace `.worktrees/sa-w1` 至 `sa-w8`；分包提交后向原工作树应用增量。
快照身份和开始前差异见 `build/sa-remediation-evidence/baseline.json`、`before.patch`。

- W1：异常任务隔离、失败回调、调度额度异常安全、有界库编码已集成；独立编译回归通过。
  传输失效和完整关闭需随 W5 集成，不单独宣称所有通道风险关闭。
- W2：观察故障保留绑定、有限重试、真实 Ops 对账、旧格式备份升级、清理保护已集成。
  持久命令声明和摘要、跨宿主防重放、提交身份预写已集成。29 个 Service 状态用例及 9 个真实宿主回执/通道用例通过。
  Studio 状态分离、编辑/运行准入保护和 OpenAPI 生成已同步；5 个相关前端用例、类型/生产构建通过。
  人工解除约束、完整结果回执读取、提交崩溃后准入恢复、清理竞争边界仍未关闭。
- W5：独立 loopback 控制连接、随机令牌/generation 协商、Process deadline I/O、有界响应队列已集成。
  实际 stdout 背压下仍可获得控制回复；修改命令的 host_generation 解码已补齐。
  普通 Service stdin 已改为有期限的非阻塞写入；3 个真实管道故障回归通过。Windows 分支尚未执行。
- W7：坏包诊断、热快照、显式刷新和安装失效已集成；1 个 SDK 隔离用例（16 个断言）及 1 个真实 Service 目录用例通过。
  全依赖闭包的编译目录选择仍需随 W6 完成，不能据目录回归宣称 SA07 关闭。
- W4：运行/存储范围故障、有限重试、原历史提交恢复和日志分段重试已集成。
  4 个相关 C++ 用例（105 个断言）通过；Service 故障查询/重试接口回归通过。
  超大事件附件、故障记录跨重启恢复、异常重收线程边界仍有缺口。
- W6：精确包身份的不可变编译缓存、独立祖先集合、累计预算已集成。
  独立 AppHost/测试目标构建通过，1 个相关用例的 4 个新增分支及既有断言通过（共 93 个断言）。
  根图统一账本、解析缓存、完整分析内存核算和轻量 Runtime 帧尚未完成。
- W3/W8：行为改造尚未完成；文件租约/提交清单、稳定分页与索引不能据其他用例关闭。

## 已集成提交与证据

分包代码提交：W1 `1d37d32` / `0242ec3`，W2 `0b0b894` / `8690d58`，W5 `c2b0872` / `d47ec61`，W2 准入索引 `fcccf60`，W4 `dfa931c`，W7 `3dadded`，W6 `ee42c89`。
原工作树以增量 patch 集成，原分支 HEAD 未移动；不能用该 HEAD 独自代表当前源码。
当前构建及聚焦测试日志复制至 `build/sa-remediation-evidence/`；未执行全量测试、模型求解、E2E、压力或跨平台认证。
原生集成 AppHost 构建通过。Studio 生产构建仍报告约 703 KiB 主 JS chunk 提示，此处未宣称优化该包大小。

此记录是持续实施状态，不是全部完成或生产认证。

## 最新集成核验（仍为增量）

- 原生 AppHost / SDK bundle 构建：`recovery-integrated-build.log`，通过。
- Service 七个相关测试文件：`current-focused-tests.log`，43 passed。
- 模块门禁：`modules-current.log`，12 modules / 0 violations。
- 字符串接口门禁：`structured-current.log`，0 violations。
- OpenAPI 同步：`openapi-sync.log`，已生成故障查询与恢复接口的消费类型。
- 上述日志均位于 `build/sa-remediation-evidence/`；W6 独立证据使用 `sa-compile-*.log`；产品集成构建证据单列。

当前逐项机器可读索引：`audit/sa-remediation-2026-09-16.json`。
源码身份由构建范围文件清单及 SHA-256 给出，不能用未移动的分支 HEAD 代替。
W6 集成原生/SDK bundle 构建通过（`compiler-integrated-build.log`）；仓外 SDK 使用新增
编译会话接口编译链接通过（`sdk-current-build.log`），未执行消费者程序。
最终集成 Service 聚焦回归仍为 43 passed；Studio 类型/生产构建通过。
SA03/SA08 未实现，其他 SA 项目仍有列明缺口，整体状态为 Implementing。
