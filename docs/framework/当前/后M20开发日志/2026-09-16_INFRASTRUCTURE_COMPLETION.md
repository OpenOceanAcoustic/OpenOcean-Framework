# 通用蓝图基础设施补全实施记录

状态：Implementing。用户批准的新计划已开始实施，尚未完成全部 W1—W7。
Domain-Marine 和模型暂停；未运行全量测试、模型、E2E、压力或长期验收。

## 已集成：GA01 / GA02

独立 worktree：`.worktrees/completion-w1`，分支 `infrastructure-completion/w1`。
开始前源码快照：8522cb6；原用户分支 HEAD 与 index 均未移动。
分包提交：f8a90b6、1b7e51f、0d67575，以增量 patch 集成。

- 调用上限仍为 64；ContextAddress 单独允许 256 段，单段长度不变。
- 解析和构造共用地址段上限，原地址编码/摘要没有改写。
- 回归覆盖 64 调用成功、65 调用拒绝、递归拒绝、地址 256/257 段边界。
- 暂停恢复夹具补齐插件身份，增加缺失身份拒绝且执行器不被调用的负向分支。
- 审计时新增的失败诊断曾在成功 Result 上触发断言；已修复其条件访问和 Catch 宏表达式。
  原始失败/编译日志保留，最终成功证据单列，不覆盖历史失败。

## 聚焦证据

路径前缀：`build/sa-remediation-evidence/`。

- `completion-test_execution_context.log`：3 cases / 269 assertions 通过。
- `completion-language-final.log`：6 cases / 52 assertions 通过。
- `completion-w1-final-build.log`：修复后的目标构建通过。
- `completion-w1-structured.log`：预算诊断经人工归类为展示文本后，结构化门禁通过。
- `completion-w1-modules.log`：12 modules / 0 violations。
- 产品与 SDK 导出构建另列 `completion-w1-product-build.log`，不能用测试链接代替产品证据。

## 尚未实施完成

W1 的回收/关闭极端异常兜底、W2 存储故障下控制与进程内暂停、W3 文件事务、
W4 持久账本及准入恢复、W5 轻量帧和完整编译账本、W6 执行闭包目录、W7 索引与安全清理均未关闭。

W2 需同时处理两条存储依赖：AppHost 控制动作前的回执写入，以及 Application 取消已暂停运行时
先读取/重写 Snapshot 的路径。只调整通道不能解决后者。补齐事务与恢复机制前不得宣称控制已完全独立。

## W4 增量：原命令结果保留与查询

独立 worktree `completion-receipts`，基线 4e098a9；实现提交 7f1abb8、回归 c88c05d，
以增量 patch 集成，原分支 HEAD/index 未移动。

- `CommandReceipts` 将不超过 16 KiB 的响应保存在回执；较大响应使用受限独立文件。
- 原始结果先提交，再原子发布引用它的完成回执；中途失败保留未确认事实，禁止重放。
- 新只读命令 `command_receipt_result` 及 capability `command_receipt_results.v1`。
  仅普通通道查询，避免大结果占用控制响应额度。
- 查询验证请求/命令身份、大小、摘要；拒绝符号链接、混合表示、损坏和无原响应的旧回执。
- 完成回执不得再次覆盖。保存的是业务响应，发送阶段追加的计时不属于持久原结果。
- 上限为 8 MiB 减 64 KiB 包装预留；不是任意大小结果存储接口。

证据位于 `build/sa-remediation-evidence/`：

- `receipt-results-build.log`：AppHost 构建通过。
- `receipt-results-pytest.log`：真实隔离宿主回归 6 passed。
- `receipt-large-results-pytest.log`：SDK 链接的工具私有大响应回归 1 passed。
- `receipt-results-modules.log`：模块门禁通过。
- `receipt-results-structured-final.log`：666 候选、0 违规；改动后的受限 JSON 文件边界已人工复核。

临时原生夹具最初以 ordered_json 的顺序敏感相等比较 JSON 对象，返回 4；
改为标准 JSON 语义比较后，正式归档回归通过。初始记录保留。

本项只补齐命令结果证据，不将提交命令完成等同计算完成。
W4 持久运行账本、重启准入恢复及 W2 存储独立控制仍未完成，整体继续 Implementing。
本次未修改或重启演示服务进程；运行中的宿主不会自动加载新二进制。

## W1 / W7 增量：线程归属与历史保护

独立 worktree `completion-ownership`，基线 `70e2e76`。实现提交 `24fe7a1`、`f2cc9da`、
`6353101`、`23a7f63`、`d30207b`、`57a29d0`，通过 patch 集成，未移动原用户 HEAD/index。

- reaper 不再将 worker 移入局部 thread；join 失败时线程句柄继续留在 RunRecord。
- 新增 worker_thread 故障，有限退避重试及显式 retry；未 join 的 owner 不释放准入。
- reaper 最终入口捕获异常，以预分配原子状态保留引擎级故障，并拒绝新的不安全准入。
- 内部构造测试探针由测试注入；生产 Engine 不提供探针，不增加用户可触发的故障配置。
- 常规 Service cleanup 保留所有场景、结果、历史；旧候选或伪造 cache 标签均跳过。
  当前 Service 无权威 orphan/cache 租约选择接口，故此兼容入口不执行删除，未宣称 Storage 回收完成。
- 删除已无调用的年龄清理和路径保护辅助代码。旧 retention DTO 保留，但不再授权删除。
- 根与文档 AGENTS 补齐线程、准入和删除所有权；CONTEXT 重写为单一当前索引，旧全文单独归档。

### 执行命令与结果

日志前缀 `build/sa-remediation-evidence/`：

- `cmake --build build/decouple-integration --target openocean_app_host test_openocean_engine openocean_sdk_bundle -j2`
  → `ownership-admission-build.log`，通过。
- `build/decouple-integration/cpp/test_openocean_engine '[reaper-ownership],[scoped-recovery],[maintenance],[run-identity]'`
  → `ownership-admission-regressions.log`，7 cases / 133 assertions 通过。
- `PYTHONPATH=service OPENOCEAN_APP_HOST="$PWD/bin/core/openocean_app_host" .venv/bin/python -m pytest service/tests/test_fastapi_ops.py::test_ops_cleanup_dry_run_apply_boundaries service/tests/test_run_reconciliation.py service/tests/test_command_receipts.py -q`
  → `ownership-service-final.log`，17 passed。
- 仓外 SDK consumer 编译链接 → `ownership-sdk-consumer.log`，通过；未执行 consumer。
- `npm run build`（studio）→ `ownership-studio-build.log`，类型与生产构建通过；大 chunk 警告保留。
- `service/scripts/export_openapi.py --check` → `ownership-openapi.log`，通过，无 wire schema 改动。
- 模块与结构化门禁 → `ownership-modules-final.log` / `ownership-structured-final.log`，12 模块、666 候选、0 违规。
- 当前改动文件 SHA256 与原 HEAD → `ownership-source.json`；不以 HEAD 单独代表脏工作树。

最初 C++ lambda 异常说明缺少 C++20 所需括号导致构建失败，已由 `6353101` 修复；
`ownership-build.log` 原始失败保留，最终构建日志独立。最初 worktree Service API 用例因未指定 AppHost 路径跳过，
随后指定真实隔离宿主重跑通过，不能计入最初通过数。

### 演示与剩余限制

确认资源 quiescent、无活动/暂停/未知记录、故障列表为空后，备份 workspace 并正常终止旧后端，
加载新 AppHost 与 Service；未执行模型。元数据位于 `build/demo-50002/services.json`。
前端 50002、后端 loopback 8765；页面、代理、健康、资源、故障、目录均 200，
证据 `ownership-demo-smoke.json`。该 smoke 不等价浏览器 E2E。

W1 仍有最终析构/关闭异常缺口；W7 尚缺权威引用删除租约和历史索引。
W2 存储独立控制、W3 根提交事务、W4 持久准入/暂停占槽恢复、W5/W6 深层解耦仍未关闭。
当前只能确认本增量的实现和聚焦验证，不能标记整体完成或 Production Closed。
