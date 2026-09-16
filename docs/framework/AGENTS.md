# AGENTS.md

本文件是 OpenOcean Framework 单仓中架构文档目录的长期思想钢印。执行任务时，优先读取根 `README.md`、本文件、`当前/` 下的事实源，再读取代码仓库实际实现。

## 事实源优先级

1. 代码仓库当前实现、测试结果、最近提交。
2. 本仓库 `AGENTS.md`。
3. `当前/` 下的 Markdown 事实源。
4. `网页/` 下的当前 HTML 预览。
5. `预归档/` 与 `归档/` 下的历史材料。

`归档/` 和 `预归档/` 是只读历史证据，不是当前需求源。除非用户明确要求追溯历史，不得用归档文件推翻当前事实源。

## 当前产品主线

OpenOcean 是通用 Blueprint-style simulation framework：

```text
Revisioned Blueprint Assets
  -> Locked Dependency Closure
  -> Data / Control / Call Graph Validation
  -> Immutable Hierarchical Program
  -> Runner / Explicit Call Frames
  -> Payload / Artifact / State
  -> RunSnapshot / Trace / Report
```

ComfyUI-like dataflow 是可参考子集，长期产品形态更接近 UE5 Blueprint：typed pins、data flow、execution/control flow、subgraph、debug/provenance、可保存、可复现、可审计的图。

## 设计边界

- Core 只定义通用图、类型、schema、manifest、compiler、runtime、cache、snapshot、report、version governance、SDK 接入边界。
- Core 不统一水声物理 payload，不冻结 Bellhop/RAM/Kraken/PE/AI provider 的专属输入输出。
- Payload 由插件作者定义，框架只审计可序列化、schema/version、adapter、cache、diagnostic、snapshot。
- Adapter 是一等模块，官方、社区、供应商 adapter 使用同一套 manifest、registry、validation、cache、diagnostic、snapshot 规则。
- YAML 只用于 manifest/config/graph draft 等 authoring 场景。Runtime payload、cache fingerprint、RunSnapshot、compiled ExecutionPlan 语义使用 typed structs 和 JSON semantic objects。

插件连接优先级：

```text
Direct field binding
  -> Declarative mapping
  -> Registered adapter module
  -> Custom adapter module
  -> Structured refusal
```

## 产品入口约束

- CLI、UI、SDK、Python、Command 不得绕过 Runner。
- Runtime 不直接执行 Graph，必须执行 GraphCompiler 产出的 ExecutionPlan。
- 报告事实源只能是 RunSnapshot，不能读取临时日志拼报告。
- 缓存 key 必须纳入 payload、schema、adapter、mapping、plugin/version、generation 等事实。

## Post-M20 Documentation Rule

M20 后的 SDK、ProcessPool、Pause/Resume、插件安装、远程 worker 等基础设施切片不再新增散落执行计划目录。默认写入：

```text
当前/POST_M20_DEVELOPMENT_CHANGELOG.md
当前/后M20开发日志/YYYY-MM-DD_<slice_name>.md
```

每条日志必须包含：状态、代码事实、设计边界、验收命令、未完成项、是否已提交。旧式散落计划若仍有保留价值，先放入 `预归档/YYYY-MM-DD_M20后原始文档预归档/`，再用开发日志固化当前口径。

## PBE-1 Production Closure Rule

PBE-1 是 M00-M20 后的生产级总收口，不是 M21。M00-M20 的 `Closed` 只表示
`Baseline Closed`；生产成熟度由
`当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/` 的状态和验收矩阵追踪。

PBE-1 固定采用批处理 DAG、控制/事件流、离散事件调度和可选固定步长时钟域。
不得把它改写为 Actor/World/global Tick，也不得把具体水声算法塞回 Core。每个阶段必须
独立测试、记录证据并提交；工作包按明确依赖并行推进。组件 Verified、产品 Integrated
和 Production Closed 分别要求组件、集成及完整生产证据，不按阶段编号串行关闭。

## Context Lifecycle Rule

当前代码已经实现协作式 pause/resume 与基于 RunSnapshot/cache boundary 的恢复；它不是
任意调用栈或插件私有状态的强制挂起。后续扩展必须继续采用协作式 pause checkpoint：

- 不做 OS 线程强制挂起。
- 不暂停任意外部命令进程。
- 不承诺从任意 C++ 调用栈中间恢复。
- Runtime 只在调度点、节点完成点、控制流迭代点进入 paused boundary。
- cancel 优先级高于 pause。
- RunSnapshot 必须记录 paused outcome、checkpoint、已完成节点、未执行节点和 resume 事实。

## Process Isolation Rule

进程级插件是默认安全边界。不要用主进程 DLL 热卸载、嵌入 Python、pybind-only 执行路径替代进程隔离。

`openocean::process::ProcessPoolManager` 是 M08/M09 进程型插件基础设施补丁：它是安全边界内的性能优化，不是第二条 Runtime 路径。只有显式实现受支持版本协议的 worker 才允许池化；版本与能力事实见根 CONTEXT.md。

## SDK Rule

SDK Toolchain 是 post-M20 插件基础设施收口切片，不是 M21。`interface_bind -> manifest/schema/stub -> apkg -> installer -> registry generation -> Runner/RunSnapshot` 是开发者路径。SDK 不重定义水声物理 payload。

领域公共契约及可直接使用的类型由独立领域库拥有；Framework SDK 提供通用生成、
注册、类型绑定、精确锁与连接分析机制。Field-Core 和模型库通过显式桥接消费公共
契约，不能成为 Framework 主进程或纯契约库的依赖。生成类型、编解码和编辑描述
来自同一版本化描述；新增独立领域包不改变既有插件和锁定计划。

连线依据稳定契约身份与显式角色，不能通过类名、继承、显示名或同名字段猜测兼容。
派生类型通过显式公共类型输出或适配器提供视图。唯一合法数据连接通过 revision
事务提交，歧义由用户选择，已占用输入不覆盖；控制流不由数据匹配隐式生成。
模型私有配置留在参数区，复杂物理校验在受管 worker 中执行。

## M20+N Acoustic Domain Rule

水声核心算法后开发进入 M20+N：Source/SL、Environment、Propagation/TL、Noise/Reverberation、Receiver、Signal Synthesis、Signal Processing、Detection/Inversion 等通过插件包和 adapter 接入。M00-M20 不因水声字段未冻结而阻塞。

## Completion Rules

- 改当前事实源时，同步检查 README、AGENTS、`当前/` 和当前 HTML。
- 影响 ABI、Schema、Cache、RunSnapshot、Runner、SDK、Process Runtime 的变更必须有测试或明确的后续验收计划。
- 声称 95% 功能覆盖必须有 feature matrix；声称 100% 测试通过必须说明执行的测试门禁。
- 不要把历史压缩包解压回默认阅读路径，除非用户明确要求恢复历史现场。

## 单仓入口

当前布局以 `当前/MONOREPO_MIGRATION.md` 为准。旧拆仓记录与压缩归档保留作历史证据。产品各组件在同一提交内协同修改，插件与算法继续独立。

## 设计要求与当前事实

用户要求和根 AGENTS.md 定义约束；代码与测试说明实际行为，不自动推翻约束。
工作包状态见根 CONTEXT.md 及各工作包记录。未验证计划不能写成实现事实。
数据依赖图、控制流图和插件调用图分别分析；嵌套可用、递归禁止，完整依赖在
准备期锁定。运行只消费不可变计划。非法结构拒绝，动态失败受预算限制且可诊断。
历史证据原样保留；可变协议版本、测试计数和临时进度不写入长期规则。

## 功能解耦与状态所有权

- 大文件治理按职责、状态所有者和依赖接口验收；不通过机械切片、巨型共享 Context、实现头或 `.cpp` 相互包含完成。
- Engine 门面只组装组件和转发公开入口；会话拥有编辑状态，准备期固定资产和依赖，运行组件拥有运行资源，观察组件仅有只读能力。
- 注册锁只覆盖预留、提交和状态转换。文件操作、进程等待、线程 join、可能回入的回调必须在锁外；跨组件预留采用异常安全的释放规则。
- 安装事务独占自身暂存和写入资源；维护准入排斥活动运行。清理失败保留资源归属与诊断，不伪装成已释放。
- Process 统一平台进程树和管道生命周期；Python 只拥有规格与协议适配。传输按字节有界，故障通知独立于响应缓存，旧进程 generation 不污染新会话。
- Service 共用后端客户端和状态仓库；Studio 编辑队列按资产会话隔离，运行观察按 run_id 隔离，过期响应不得覆盖新状态，冲突不得自动重放修改。
- 模块与工具清单包含私有实现的唯一归属、显式依赖和受影响验证；第三方实现依赖不能无必要地传播到全部模块或 SDK 消费者。
- Runtime 继续拥有绑定与 Snapshot 协调，复用 Compiler、Runner、Project、调度/激活和复合包服务；不得复制控制语义或执行路径。
- 文档分别记录设计要求、代码事实、静态检查、已运行测试与生产认证。用户暂缓测试时，配套回归仍需记录且明确未运行，历史证据不得认证新代码。

## 类型化开发接口

新增内部与开发者接口优先使用类型化值、带方向的端口对象和独立身份类型；封闭选项用枚举或带标签联合。领域可扩展角色保留注册身份，不能硬编码为 Framework 水声枚举。文本解析和编码收敛在协议边界，保持稳定身份；函数负责转换，拥有生命周期的对象管理资源，两种声明风格共用既有执行路径。

## 结构化值与身份边界

- 内部计算传契约类型或已校验 JSON 对象；生命周期使用有明确状态所有权的对象，转换使用返回 Result/Status 的类型化函数。对象和 JSON 字符串不能共用混合参数。
- JSON/YAML 解析复用统一受限库入口，重复键、非法数值、标签/别名循环和预算超限均明确失败。字面字符串不因内容像 JSON 而变成对象；Tensor 元数据不等同完整数值内容。
- 内部注册、寻址、帧归属和依赖遍历使用强类型身份、端点、路径段。旧点路径/占位符只在兼容或准备边界解析；展示串不参与语义身份。Identity 拥有规范编码，既有外部包摘要遵循原格式。
- 新旧字段同时出现必须拒绝；兼容层与内部对象链分开。每个解析或复合字符串键候选记录分类、所有者和依据，静态门禁不等同运行正确性证明。

## Performance Ownership Rules

Directory descriptions are immutable generation-scoped snapshots; executable integrity is
checked within each run preparation. Keep request correlation independent of waiting,
reserve bounded control capacity, and never replay timed-out mutations automatically.
Read-only polling must not create durable writes. Retire active run objects only after
history publication and owned cleanup; preserve failed publication ownership and admission.
Evict only reconstructible caches, never published results or history references. Immutable
payload references carry their resource lifetime; transport optimizations preserve physical
values, provenance and cancellation/commit boundaries. Performance targets require measured
evidence at the final source and dependency lock, separate from compilation.

### 取消、观察与失败所有权

子激活共享父运行控制及预算；输出原子提交前再次检查取消。任务异常退出必须先等待
已拥有的异步回调结束，不能留下对栈状态的引用。缓存异常保留诊断，可回退计算，不能伪造输出。
Service 观察请求不持会话事务等待宿主；发布时检查当前记录。结果未知的修改保留关联身份及
资源归属，不能自动重放。上传限额在库解析器接收字节时生效；清理错误不覆盖原始结果。

### Receipt and observation ownership

A communication failure is not a computation terminal state. Keep last confirmed
business state separate from transport health and reconciliation, retaining admission
and resource ownership for unknown outcomes. Durable command claims bind request
identity, semantic digest and host generation; claimed mutations never replay after
a timeout, disconnect or restart. A submission acknowledgement is not proof that a
run completed. Independent control I/O must remain usable under ordinary output
backpressure. Publish bounded fallback errors without re-encoding the failing value.

## 线程回收与删除所有权

join 失败必须保留线程句柄及资源所有者，不以 detach 或提前释放准入代替回收。
回收器故障保留诊断并限制无法安全回收的新工作。常规清理不得按年龄或路径标签删除
历史、已发布结果和作者资产；资源删除需要权威所有权及排他引用检查。
