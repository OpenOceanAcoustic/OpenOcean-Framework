# Marine 领域契约集成与静态审计

日期：2026-09-14。Framework 基线 `33fadc9`，开发分支 `feat/domain-contracts`；独立领域仓库 `OpenOcean-Framework-Domain-Marine`，初始实现 `ba95082`。最终 Framework 行为源码 `54102fa`；领域消费修复 `efe8491`。文档提交不改变该行为身份。

状态：实现与静态审计，工作包 Implementing。用户明确暂缓测试、浏览器 E2E、模型运行、基准与压力验收；本记录不标记 Verified 或 Production Closed。没有生成新的覆盖率、数值正确性或运行稳定性报告。

## 架构及交付

```mermaid
flowchart LR
  D[独立领域契约描述] --> G[Framework 通用生成器]
  G --> T[C++ / Python 类型与 codec]
  T --> N[类型驱动节点声明]
  N --> P[包与精确依赖锁]
  P --> E[后端完整对象连接分析]
  E --> S[Studio 参数区与自动连接]
  E --> C[Compiler 不可变计划]
  C --> R[统一 Runner / 受管 worker]
  R --> B[领域校验与 Field-Core 桥接]
  B --> O[公共结果及显式展示投影]
  O --> V[Snapshot / Service / Studio]
```

Framework 保留四层与 12 个 C++ 模块，不链接 Field-Core 或海洋模型。独立领域库是公共类型权威；模型、数据库或自研数据源均为消费者。复用 Project 编辑事务、Compiler、Runtime、Artifact、Process、SDK Builder/Installer 和 Python worker，没有另建图执行器。

| 所有权 | 实现与路径 |
| --- | --- |
| Framework Contracts | `contracts/domain_contract.hpp`、`src/contracts/domain_contract.cpp`：有界描述解析、不可变闭包、通用结构校验和 Artifact wire 身份 |
| Framework Plugin Package | typed `ContractTraits`、契约 catalog 安装、SemVer requirement 解析、spec v3 必需能力及旧格式拒绝规则 |
| Framework SDK 工具 | `sdk/python/openocean_sdk/`：描述生成、C++/Python 模型、显式类型绑定、参数描述、实际 Python 包规格；SDK bundle 分发同一源码 |
| Framework Compiler/Runtime | 闭包进入计划/缓存身份；运行输入、成功输出、缓存恢复均校验；失败输出不保留成功数据 |
| Framework Application | 安装包准备期解析 Python 环境与精确 executor key；主图及 composite 共用受管执行适配；编辑完整对象候选与 revision 事务 |
| Framework Service/Studio | 元数据完整传输、whole-object ports、私有选项区、唯一自动匹配与歧义选择、按运行读取和渲染网格 |
| Domain Marine | `marine-base`、`marine-environment`、`acoustic-field` 独立包描述/版本/目标；构造类型、物理校验、来源、配置与导入 |
| Domain 模型与展示插件 | Field-Core 显式桥接、Bellhop2D/RAM ModelSession、模型私有 options、公共 TL/复声压与通用展示投影 |

独立新信号包不会重写旧生成类型或旧锁。Python 类型声明的依赖锁包括没有被字段直接引用的声明依赖，例如校验器包。直接继承不授予公共身份；组合/派生视图通过真实投影出的显式 Base 输出使用。自动连接不插入适配器、不覆盖已有输入、不根据字段名猜测整体语义、不修改控制流。

## 数据、版本与运行规则

- 契约描述 `openocean.contract-package.v1`，首批逻辑包 `0.1.0-alpha.1`，公共契约 `1.0.0`；身份使用稳定 ID、精确版本和原始 UTF-8 SHA-256。
- requirement resolver 支持精确、`^`、`~` 和比较器交集，单次 catalog 快照解析后返回精确锁。预发布需显式授权；构建标识同优先级歧义拒绝。固定依赖与根选择冲突报错，不暗中回溯降级。不同不兼容主版本应有独立公共契约 ID。
- 主进程执行通用结构校验；物理与模型能力校验在受管领域 worker 中，在 ModelSession 计算前执行。公共 3D/时间表达不意味着模型支持该全部子集。
- Python worker 使用所有数据端口，参数与数据分开；输出集合逐项校验后提交。每次激活独占 staging；文件 Artifact 保留原相对地址并携带宿主授权 base_root，防止重复节点/调用覆盖。
- solver grant 由宿主覆写为有限额度并进入身份，插件不能提高额度。受管 Process 负责硬超时/取消及进程树；FieldRuntime 是内部求解资源额度，不是第二套图调度器，也不是 OS RSS 安全沙箱。
- 通用展示协议为 `openocean.scalar-grid.v1`，明确轴、单位、参考、flat y-major 值及 validity。Snapshot 使用 AtomicFileWriter 持久化；Service 根据所属运行输出的摘要 URI 读取，验证路径、大小、摘要；Studio 隔离过期响应。最多 8 MiB/65536 cells，不对任意 JSON 推断水声含义。

## 随实施修复的静态问题

| 问题与触发 | 影响 | 实现修复 | 待运行回归 |
| --- | --- | --- | --- |
| Python 多端口/嵌套复用旧单输入或 manifest 键 | 丢输入或版本/节点串用 | 逐端口绑定、按 plugin/version/manifest 准备 executor、帧内参数 | 两输入、两输出、多版本/嵌套 |
| 多次 worker 激活共享 staging | 文件覆盖及清理误删 | ScopedTempDir 每激活所有权、成功文件保留授权根 | 重复 basename、失败/取消隔离 |
| 错误第二输出及无效缓存值 | 部分输出泄露为成功 | 全输出检查与失败缓存恢复回滚 | 首输出合法/次输出非法 |
| 契约仅间接提供校验器 | 依赖身份漏项 | Python 完整声明闭包进入 lock，生成按自身闭包稳定 | 未引用字段依赖、新包不改变旧生成 |
| Snapshot 从任意 payload 发现预览/Artifact | 深嵌套或重复 JSON 成员 | Contracts 有界解析器覆盖所有发现入口 | 深度 10000、重复键、binary 回退 |
| 旧 UI 请求到达新资产/运行 | 当前显示被旧响应覆盖 | 会话编辑队列和 run/output 身份守卫 | retired session、late preview |

## 编译与静态证据

运行测试没有执行。以下是构建、生成或静态命令，不是模型/图执行：

- 根 `build/decouple-integration`：Linux GCC 15.2，C++20，warnings-as-errors，测试 OFF；编译链接 AppHost、Plugin Builder、Installer、SDK bundle。日志 `build/domain-final-build.log` 和最后有界解析补丁的 `build/domain-final-preview-build.log`。
- `python3 scripts/quality_gates/check_modules.py`：12 个模块，0 所有权/依赖违规。
- 修改 C++ 文件 clang-format 18.1.8 dry-run；日志 `build/domain-format.log`。Python SDK、Service、领域源码及回归文件 compileall/AST；未启动 unittest/pytest。
- 新增/修改 C++ 回归翻译单元采用 `-fsyntax-only -Wall -Wextra -Werror`，包括 typed contracts、自动连接、Python、ScopedTempDir、Snapshot；未生成/执行测试运行结果。
- Studio `npm run build`：tsc 与 Vite 生产打包。存在主 bundle 大于 500 kB 的构建提醒，不作为运行性能通过证据。
- 使用已有 Service venv 的 `scripts/sync_openapi.py`：重新生成三个消费者与锁，无额外差异。系统 Python 无 FastAPI，切换至已配置 venv 后完成。
- 领域精确 Core/RayMode/PE 源码重新编译安装；CPython 3.11、3.14 桥接模块编译链接。最终模型包使用 CPython 3.14 ABI，需要相同目标解释器/平台；不是跨平台通用二进制。
- 领域 C++ 仓外 SDK 消费者和 BlueprintDocument 导出工具编译链接；后者只生成可导入蓝图，未执行模型。公共 wheel 和安装清单不包含私有求解器与选项。
- 三个实际 APKG 由正式 Framework Builder 构建，原目录已有输出时 Builder 拒绝覆盖，最终使用新的 `build/packages-final/`。最终摘要另列于构建记录。

组件细节：[G0](2026-09-14_DOMAIN_CONTRACT_G0.md)、[SDK](2026-09-14_DOMAIN_SDK_IMPLEMENTATION.md)、[编辑器/展示](2026-09-14_DOMAIN_EDITOR_W3.md)。领域仓库 `CONTEXT.md`、README、ADR 和 `models.lock.json` 记录公开 SDK、模型限制及精确源码。构建产物不提交 Git。

## 未运行门禁与限制

所有新增的跨语言往返、契约篡改/缺失、兼容范围、安装失败、输入错误、自动连线歧义/非法环/revision、增量包、取消、嵌套隔离、Artifact 损坏、过期 UI 响应等回归 **均未运行**。真实双模型闭环与数值意义、真 Service 浏览器 E2E、Windows、sanitizer、覆盖率、Trace 开销、1h/8h 稳定性均无本候选通过证据。

首批模型桥接明确二维单源单频、垂直平面和支持的水文/边界子集；不支持的表示显式拒绝。NumericField 文件 Artifact 校验身份、大小、摘要与共享物化预算；共享内存物化、复杂边界转换及大结果嵌套 Artifact 发布尚未扩展，当前模型结果受内联上限限制。

契约 catalog 自身原子提交不等于契约与执行插件两个 catalog 的崩溃原子事务；后续插件安装失败可能留下可复用的不可变契约条目，旧身份保持不变。前轮安装跨进程租约、运行历史淘汰、Trace 性能及双平台资源清理等风险继续保留，见根 CONTEXT 和领域改造前快照。

完整市场服务、数据库连接器、信号算法及模型 options 动态端口属于后续增量；本轮没有自动改写用户既有图。

## 最终构建包身份

目录：兄弟领域仓库 `build/packages-final/`；由最终生成类型和 Framework SDK 源码重新生成规格后构建。Builder 正式输出的包摘要：

| 包 | digest |
| --- | --- |
| openocean.marine.sources | `xxh256:9e4d6a5d09796d8672c2bfdb2cc431c9f07bb0fc27c86d4a2d2d2a790989e427` |
| openocean.marine.bellhop2d | `xxh256:76922134f4bffbadc6c5eceb1de15b0649e605c55c409327d46a24826a925d0d` |
| openocean.marine.ram | `xxh256:b6a7abd67511a1949dde926eb21aaa8b4e73e25cda957f811c1d8f389e1a2c5d` |

领域仓库已创建独立 private origin，沿用 Framework 可见性。包和模型构建产物保留在 workspace，未发布为跨平台发行物。
