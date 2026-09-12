# Unified Interface Bind、Builder 与蓝图节点生成 v1

## 目标

本切片冻结 PBE 高级扩张，完成真实插件产品链的统一生产入口：

```text
SDK binding + openocean_add_plugin() ----+
                                        +-> Canonical PluginPackageSpec
Builder 前端 + 已有 EXE -----------------+-> Official Builder -> .apkg
                                                            -> Installer
                                                            -> Studio Templates
                                                            -> Runner/Snapshot
```

`.apkg` 是唯一插件容器。Algorithm、Adapter、Source、Sink、Visualization
均为普通进程插件，仅通过 `node_role` 分类；不存在 `.adapter` 私有格式。

## Canonical 事实源

格式固定为 `openocean.plugin_package_spec.v1`，至少审计：

- plugin id/version/ABI/license/runtime requirements；
- 一个或多个 node 及其 `node_role`；
- payload schema、字段 socket、widget/default/required/unit/shape/semantic tags；
- Native Worker 或 Generic CLI 执行声明；
- Adapter source/target schema、lossless/deterministic/stateful/streaming；
- runtime 文件、资源预算和 sample。

Installer、Engine、Studio 和 Validator 只读取安装包内规范与生成物，不执行插件私有 binding。

## SDK 路径

SDK 新增 `openocean_add_plugin(TARGET ... BINDING ... WORKER ... OUTPUT ...)`。
开发者只提供 binding 与 worker；CMake 自动编译 descriptor exporter、生成 canonical JSON，
并调用官方 Builder。OOB Demo、OOB Artifact Adapter、File Export 已迁移到该路径，
原 `plugins/package_builder.cpp` 删除。

## 已有 EXE 路径

Builder 前端提交 canonical JSON，再调用：

```text
openocean_plugin_builder build --spec package-spec.json --output plugin.apkg
```

- Native Worker 使用 OpenOcean process worker/Stable ABI 协议。
- Generic CLI 只允许声明式 argv、stdin JSON、stdout JSON和受控文件映射。
- 禁止 shell、PowerShell、Python wrapper 和任意脚本。
- CommandRuntime 负责无 shell 启动、临时目录、超时、字节上限、退出码和清理。

## Studio 语义

Studio 从 canonical node role 和 payload schema 生成节点：

- 左侧 input field sockets；
- 右侧 output field sockets；
- 未连接输入字段显示 schema 驱动控件；
- 值优先级为上游连接、BlueprintDocument 固定值、schema default；
- 不兼容连接查询 Adapter Registry，只推荐、不自动插入。

Adapter 推荐按明确的 source/target schema contract 匹配，不允许通过插件名称猜测。

## 安全边界

- Builder 独占 ZIP、canonicalization、digest 和依赖收集。
- Installer 独占 Zip Slip、digest/ABI/schema 校验与原子安装。
- FastAPI Builder 页面只写临时 canonical spec 并调用官方 Builder。
- Generic CLI 直接 argv 启动，不经过 shell。
- 多节点包按 `manifest_node_id` 解析各自 stub，不能默认使用包内第一个节点。

## 验收矩阵

| 项目 | 标准 | 当前状态 |
| --- | --- | --- |
| Canonical spec round-trip | 非法 role/adapter/script 拒绝 | Implemented |
| SDK CMake 自动打包 | 外部 fixture 不含自定义 builder | Targeted passed |
| OOB 三插件迁移 | 三个压缩 `.apkg` 含 spec/manifest/runtime | Targeted passed |
| Node role 分类 | Engine 不按名称猜测 | Targeted passed |
| Adapter 推荐 | 精确 contract 匹配且不自动插图 | Implemented |
| Generic CLI | 官方 Builder 打包并由 CommandRuntime 执行 | Verified |
| Builder 前端 | FastAPI 调官方 Builder并预览 spec | Verified |
| 全量 C++/Python/UI/OOB E2E | 全部通过 | Verified |

## 验收事实

- Framework GCC Debug 全量构建通过，CTest `101/101` 通过。
- FastAPI/Python：`25 passed, 1 skipped`；包含 Builder 前端成功打包路径，skip 为既有显式跳过项。
- Studio：Vitest `17/17`、TypeScript 与 Vite production build 通过。
- 外部 OOB 工程仅使用复制 SDK bundle，通过 `openocean_add_plugin()` 自动生成三个压缩 `.apkg`。
- 真实 Chromium E2E `2/2` 通过；OOB -> Adapter -> File Export 导出 128-byte artifact，SHA-256 为
  `e1312aa2f532b2c9519b30ca083b48ffd3baccfb4dd98a068c1486dc8c53ce5c`。
- socket 直连同时审计基础类型、shape、unit 与 target semantic tags；不兼容时只推荐显式 Adapter。
- Windows 深工作区通过短路径隔离 staging 构建，避免生成 stub 时触发传统路径长度限制。

## 暂缓

- 不支持任意适配脚本。
- 不自动插入 Adapter。
- 不定义统一水声物理 payload。
- Builder 前端 v1 不替代 SDK 的 typed binding；复杂 schema 可导入 canonical JSON，后续再增强表单编辑器。

## 2026-07-13 事实纠偏

早期 128-byte `.dat` 结果只属于打包 fixture，不能作为真实 OOB 产品闭环证据。当前权威结论
改为 `2026-07-13_Real_OOB_Interface_Bind_SHD_Closure_v1.md`：安装后的 OOB 卡片由
`interface_bind` 自动生成 16 个输入 socket，调用真实 OOB worker，显示捕获的 console
diagnostics，并经共享内存、显式 Adapter 和 File Export 导出真实 `.shd` artifact。
