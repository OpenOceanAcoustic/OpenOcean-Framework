# OpenOcean 2026-06-16 基础设施代码审计与加固执行计划

日期：2026-06-16  
审计视角：架构工程师  
审计对象：OpenOcean-Framework 本轮 C++ 基础设施建设代码与 M00 质量门禁  
依据文档：

- `当前/智能体工作包/C++模块/README.md`
- `当前/智能体工作包/C++模块/M00_cpp_project_scaffold_quality_gate.md`
- `评审/2026-06-15_C++基础设施设计评审/README.md`
- `执行计划/2026-06-15_评审后执行计划/README.md`

## 1. 审计结论

本轮基础设施建设已经从“代码散落、入口不稳定”推进到“具备根目录 CMake 入口、基础测试发现能力、Agent 基础契约和部分 MSVC 兼容修复”的状态，可以作为 M00 修复迭代的起点。

但从总体设计理念看，当前还不能视为稳定基础设施层。它更接近“可构建骨架”，尚未完全达到“可复用、可审计、可扩展、可被后续 M01-M06 可靠承载”的要求。

建议继续安排一次 P0 级基础设施加固迭代，目标不是扩展新功能，而是把 M00 质量门禁、C++ 基础设施边界、测试治理和跨平台稳定性补齐。

## 2. 与总体设计理念的对照

| 总体理念 | 当前状态 | 结论 |
| --- | --- | --- |
| C++ First 是核心骨架 | C++ 模块已具备 base/runtime/concurrency/memory/cache/resource/logging/diagnostics 目录和测试 | 方向正确，但基础设施尚未冻结 |
| 文档是契约 | 已新增根目录 `AGENTS.md`，但代码侧仍缺少可机器检查的契约门禁 | 需要把契约转成 CI/CTest/静态检查 |
| 插件是边界 | 当前仍处基础设施阶段，尚未进入插件接入 | 应先锁定 include/src 边界，防止后续插件依赖内部实现 |
| UI 是表达层 | 当前基础设施没有引入 UI 依赖 | 符合要求 |
| Python 是可选 Worker | 当前 C++ 核心未嵌入 Python Runtime | 符合要求，但 pybind11 include 暴露策略后续要收敛 |
| 可复现仿真最小闭环 | M00 尚未完全完成，Runtime/Cache/RunSnapshot 仍需后续模块接力 | 不应进入大规模真实模型适配 |

## 3. 是否需要进一步改进

需要。原因不是本轮修复失败，而是本轮主要解决“能否配置、构建、注册测试”的入口问题；而总体架构要求基础设施层承担更长期的系统职责：

1. 后续模块必须能稳定依赖根目录质量门禁。
2. Agent 必须能从目录结构、CMake、测试命名中自动判断模块边界。
3. 插件、Runtime、Cache、RunSnapshot 之前必须先稳定错误模型、资源生命周期和诊断路径。
4. Windows/MSVC 修复不能引入新的跨平台退化。
5. 测试自动发现不能靠隐藏排除列表长期维持。

## 4. 设计模式使用建议

需要引入设计模式，但只在稳定扩展点使用，不能为了“模式化”而增加抽象层。

推荐原则：

- 优先使用 C++ 语言级 RAII 和值语义，而不是复杂继承树。
- 当存在两个以上真实实现或后续模块明确需要替换行为时，再抽象接口。
- 抽象必须服务于 Manifest、Schema、PinType、Runtime Adapter、Cache、Resource 这些已被总体设计确认的契约。
- 不为单一调用点提前创建接口。

建议采用的轻量模式：

| 模式 | 使用位置 | 目的 | 当前行动 |
| --- | --- | --- | --- |
| RAII | `ResourceLease`、`ScopedTempDir`、`AtomicFileWriter`、`PooledPtr` | 资源所有权、失败清理、异常安全 | 必须强化 |
| Adapter | Command Plugin、Python Worker、未来 C++ Plugin | 让外部能力只通过 Runtime Adapter 接入 | M08/M09 前冻结接口 |
| Strategy | CachePolicy、ThreadPool 调度策略、失败传播策略 | 允许策略变化但不污染调用方 | 仅在第二种策略出现时抽象 |
| Factory/Registry | Schema Registry、PinType Registry、Plugin Manifest Registry | 管理可发现类型和插件声明 | M02/M04 前设计评审 |
| Builder | FingerprintBuilder、DiagnosticBuilder、ExecutionPlanBuilder | 保证字段顺序、必填项和可审计输出 | M05/M10/M11 前引入 |
| Null Object | DiagnosticSink、LogSink | 测试和禁用日志时减少空判断 | 可作为低风险改进 |

不建议当前引入：

- 大型 Service Locator。
- 全局 Singleton 注册中心。
- 深层继承式插件基类体系。
- 为每个类强行加 interface。
- 通用 `util` 聚合模块。

### 4.1 轻量化设计模式落地流程

后续模块设计时，按以下流程判断是否引入设计模式。

```text
需求或代码问题
  -> 判断是否影响长期契约
  -> 判断是否存在稳定扩展点
  -> 选择最小可用模式
  -> 写接口草图和失败模式
  -> 补测试矩阵
  -> 通过人工评审或记录暂缓原因
```

### 4.2 第一步：识别长期契约

只有影响长期维护成本的对象才进入模式设计流程。优先检查：

- 是否会被 M01-M20 多个模块依赖。
- 是否会跨越 C++ core、plugin、CLI、Runner API、UI 边界。
- 是否会进入持久化文件、缓存指纹、RunSnapshot 或报告。
- 是否会影响用户可见错误、诊断定位或复现实验。
- 是否涉及资源生命周期、线程安全、取消、失败清理。

如果答案都是否，先用普通函数、普通类和值类型实现，不引入额外抽象。

### 4.3 第二步：判断扩展点是否真实存在

扩展点必须满足至少一个条件：

- 已经存在两个以上实现，例如 `ConsoleLogSink` 与 `NullLogSink`。
- 总体设计明确要求后续会出现多个适配对象，例如 C++ Plugin、EXE Plugin、Python Worker。
- 策略会被用户或运行配置切换，例如 cache policy、失败传播策略、调度策略。
- 对象构造必须保证字段完整、有序、可审计，例如 Fingerprint、Diagnostic、ExecutionPlan。

如果只有一个实现，并且未来扩展还不确定，不创建 interface。可以先把实现保持局部、测试充分，等第二个实现出现再提取模式。

### 4.4 第三步：按问题选择最小模式

| 问题类型 | 首选模式 | 输出形态 | 禁止做法 |
| --- | --- | --- | --- |
| 资源需要自动释放 | RAII | move-only handle / lease / guard | 裸指针逃逸、手动成对 open/close |
| 外部能力需要接入 Runtime | Adapter | `RuntimeAdapter` 风格小接口 | 让 Runtime 直接知道 EXE/Python/UI 细节 |
| 可发现类型或插件声明 | Registry/Factory | registry + manifest/schema 校验 | 全局 Singleton 或 Service Locator |
| 复杂对象需可审计构造 | Builder | builder + required-field validation | 让调用方手工拼字段顺序 |
| 行为策略可切换 | Strategy | policy object / enum + strategy | 为单一策略提前建继承树 |
| 可选输出目标 | Null Object | `NullLogSink` / `NullDiagnosticSink` | 到处写空指针判断 |

### 4.5 第四步：设计产物模板

每次引入轻量模式，必须在模块设计或 PR 说明里给出以下信息：

```text
模式名称：
使用模块：
要保护的长期契约：
为什么现在需要：
为什么不用更重的模式：
公开接口草图：
所有权与生命周期：
线程安全约束：
失败模式：
测试矩阵：
人工评审点：
```

### 4.6 第五步：模块应用顺序

| 阶段 | 允许引入的模式 | 设计重点 |
| --- | --- | --- |
| M00 | RAII、Null Object、少量 Builder | 质量门禁、资源清理、诊断默认实现 |
| M01-M02 | Registry/Factory、Builder | Core Types、Schema、Manifest 契约冻结 |
| M03-M05 | Builder、Strategy | Graph、PinType、ExecutionPlan、编译诊断 |
| M06-M11 | Strategy、Adapter、RAII | Runtime、Cache、RunSnapshot、失败传播 |
| M08-M09 | Adapter | EXE Plugin、Python Worker 与 Runtime 隔离 |
| M15-M18 | Adapter、Null Object | CLI、Report、Runner API、UI 边界 |
| M19-M20 | Strategy、Registry | 版本治理、迁移策略、E2E 回归 |

### 4.7 评审通过标准

引入设计模式必须同时满足：

- 调用方需要知道的概念减少，而不是增加。
- 测试可以围绕接口覆盖关键失败路径。
- 实现细节被收拢到一个模块内。
- 不新增隐藏全局状态。
- 不破坏 include/src 边界。
- 不让插件、UI、Python Worker 反向污染 C++ core。

若无法满足这些标准，应暂缓抽象，先保留简单实现并记录后续触发条件。

## 5. 发现的架构问题与改进措施

### A1 根目录质量门禁仍需固化

现象：根目录已具备 `CMakeLists.txt` 和测试注册入口，但 Visual Studio 多配置生成器需要 `ctest --test-dir build -C Debug` 才能运行实际测试。

风险：文档验收命令与 Windows 本地实际命令存在差异，后续 Agent 可能误判“测试未发现”或“测试不可运行”。

改进措施：

- 在 M00 文档中补充多配置生成器测试命令说明。
- 增加 `CMakePresets.json`，提供 `msvc-debug`、`ninja-debug` 等稳定入口。
- 让执行计划中的质量门禁区分“通用命令”和“Windows/MSVC 命令”。

验收：

```powershell
cmake --preset msvc-debug
cmake --build --preset msvc-debug
ctest --preset msvc-debug --output-on-failure
```

### A2 测试自动发现策略需要治理

现象：当前测试注册依赖 `GLOB_RECURSE` 自动发现，并通过排除 `all_tests`、`manual_verify`、`test_new_modules` 等文件维持稳定。

风险：旧测试、手工验证文件或聚合测试一旦进入 `cpp/tests`，可能破坏 CTest；排除列表会持续增长，降低 Agent 可预测性。

改进措施：

- 将自动测试、手工验证、历史聚合测试拆目录：
  - `cpp/tests/unit/`
  - `cpp/tests/integration/`
  - `cpp/tests/smoke/`
  - `cpp/tests/manual/`
  - `cpp/tests/legacy/`
- CTest 只自动发现 unit/integration/smoke。
- manual/legacy 测试必须显式注册，默认不进入质量门禁。
- 测试命名统一为 `test_<module>_<behavior>.cpp`。

验收：

- 删除硬编码排除列表后，默认 CTest 仍稳定运行。
- `manual` 和 `legacy` 目录不会被默认注册。

### A3 CMake 依赖策略存在离线构建漏洞

现象：文档要求优先使用 vendored dependencies；当前 Catch2 本地不存在时会 FetchContent 联网拉取。

风险：CI、离线环境或受限网络下配置失败；也会破坏“基础设施可复现”要求。

改进措施：

- 默认禁止 FetchContent 联网拉取。
- 增加显式选项 `OPENOCEAN_ALLOW_NETWORK_DEPS=OFF`。
- 当 Catch2 缺失且不允许联网时，配置阶段给出结构化 fatal message，提示如何补齐 vendored dependency。
- 第三方依赖版本写入 `third-party/README.md` 或 dependency manifest。

验收：

- 默认离线配置不会尝试联网。
- 缺依赖时错误消息可操作。

### A4 跨平台代码仍有 Windows 修复外溢风险

现象：部分 Windows/MSVC 修复可能引入非 Windows 编译退化，例如平台头文件、文件打开模式、路径处理、原子替换语义。

风险：基础设施层应支持多平台；单平台修复若没有 Linux/Clang/GCC 验证，会在后续 CI 中反复回归。

改进措施：

- 平台相关头文件必须放入 `_WIN32` 条件分支。
- 文件系统、原子写入、路径和进程句柄建立 platform adapter 层。
- 添加 Windows + Linux 的最小 CI 矩阵。
- 为 `AtomicFileWriter`、`ScopedTempDir`、`ResourceManager` 增加跨平台行为测试。

验收：

- MSVC Debug 通过。
- Clang 或 GCC Debug 通过。
- Resource/Atomic file tests 在 Windows 与 Linux 行为一致。

### A5 错误模型与诊断模型尚未完全贯通

现象：基础错误类型存在，但 Runtime、Resource、Cache、Logging、Diagnostics 之间还没有统一的错误分类、字段路径、RunId/NodeId 贯通规则。

风险：后续 UI、Runner API、Report、RunSnapshot 无法稳定定位失败原因。

改进措施：

- 定义统一错误分类：用户错误、模型错误、系统错误、取消、内部错误。
- `Status`/`Error` 增加可选上下文字段，至少支持 module、operation、field_path、suggestion。
- `Diagnostic` 与 `Status` 建立明确转换规则。
- Runtime 任务失败必须能生成 Diagnostic，并可绑定 RunId/NodeId。

验收：

- Resource failure 可转 Diagnostic。
- Runtime task failure 可绑定 NodeId。
- Diagnostic 可被日志和未来 Report 复用。

### A6 基础设施对象关系需要可机器检查

现象：文档规定依赖方向为 base <- diagnostics/logging、base <- memory/concurrency/resource/cache/runtime，并禁止 memory/concurrency/base 反向依赖 Runtime/Plugin/UI。

风险：靠人工记忆无法长期保证；后续 Agent 容易为了快速实现跨层 include。

改进措施：

- 增加 include dependency check 脚本。
- 禁止 `cpp/include/openocean/memory`、`concurrency`、`base` include `runtime`、`plugin`、`ui`。
- 在 CTest 中加入 architecture boundary test。
- `AGENTS.md` 作为人类/Agent 契约，脚本作为机器门禁。

验收：

```powershell
python scripts/check_cpp_boundaries.py
```

### A7 覆盖率与压力测试尚未形成门禁

现象：文档要求核心逻辑覆盖率目标 95%，并要求线程池、对象池、缓存、资源、Runtime 有压力与回归测试；当前主要是单元测试和 smoke 级别。

风险：并发、生命周期和缓存问题不会在普通 happy path 中暴露。

改进措施：

- 增加 `OPENOCEAN_BUILD_STRESS_TESTS` 选项，默认关闭。
- 增加 stress 测试目标：thread_pool、object_pool、cache_store、resource_cleanup。
- 覆盖率先作为报告门禁，不立即阻断开发；M03 前再决定是否硬门禁。
- 将失败路径测试列为 M00/M01/M06 的强制验收。

验收：

```powershell
cmake -S . -B build -DOPENOCEAN_BUILD_STRESS_TESTS=ON
cmake --build build
ctest --test-dir build -C Debug -L stress --output-on-failure
```

## 6. 建议新增执行任务

| 任务编号 | 名称 | 优先级 | 阶段 | 产出 |
| --- | --- | --- | --- | --- |
| INFRA-H01 | CMakePresets 与根质量门禁固化 | P0 | M00 | presets、文档、CTest 验证 |
| INFRA-H02 | 测试目录治理与 CTest 注册规则 | P0 | M00 | unit/integration/smoke/manual 分层 |
| INFRA-H03 | 离线依赖策略收敛 | P0 | M00 | `OPENOCEAN_ALLOW_NETWORK_DEPS` 与依赖说明 |
| INFRA-H04 | 跨平台资源/文件系统适配检查 | P0 | M00/INFRA-05 | platform adapter 与跨平台测试 |
| INFRA-H05 | 错误模型与 Diagnostic 贯通 | P1 | M00/M06 | 错误分类、上下文字段、转换测试 |
| INFRA-H06 | 架构边界机器检查 | P1 | M00-M06 | include dependency check 脚本 |
| INFRA-H07 | 覆盖率与压力测试入口 | P1 | M00-M06 | coverage/stress CMake option 与测试标签 |
| INFRA-H08 | 轻量化设计模式落地流程 | P0 | M00-M06 | 模式触发条件、接口草图模板、评审清单 |

## 7. 对现有执行计划的调整建议

### 7.1 `02_next_work_breakdown.md`

在 P1 前增加一个 P0b：基础设施加固。

建议内容：

- 固化根目录质量门禁。
- 治理测试发现和测试目录。
- 收敛离线依赖策略。
- 增加跨平台基础设施检查。
- 建立架构边界机器检查。

### 7.2 `03_agent_execution_queue.md`

在第一批任务前插入：

| 优先级 | 任务 | 模块 | Agent 可独立做 | 人工评审 |
| --- | --- | --- | --- | --- |
| P0-0 | 基础设施加固 | M00 | 部分 | 必须 |

### 7.3 `04_review_gates.md`

在 D0 与 D1 之间增加 D0.5 Infrastructure Gate：

- 根目录 presets 可用。
- CTest 默认测试集合稳定。
- 无默认联网依赖拉取。
- include 边界检查通过。
- MSVC 与至少一个非 MSVC 工具链通过基础构建。

### 7.4 `05_risk_register.md`

新增风险：

| 风险编号 | 风险 | 等级 | 缓解 |
| --- | --- | --- | --- |
| R11 | M00 仅停留在可构建，未形成可持续门禁 | 高 | 增加 presets、CTest 标签、边界检查 |
| R12 | 自动测试发现混入手工/遗留测试 | 中 | 测试目录分层，默认只跑稳定测试 |
| R13 | 本地缺依赖时隐式联网拉取 | 中 | 默认禁止网络依赖，显式开关控制 |
| R14 | Windows 修复引入跨平台回归 | 高 | 平台适配层 + CI 矩阵 |

## 8. 暂不建议做的事

- 不建议现在引入完整插件 SDK。
- 不建议现在推进 UI 集成。
- 不建议现在引入大型热更新机制。
- 不建议为了设计模式重写现有基础设施。
- 不建议把所有基础设施抽象成通用 service/interface。

## 9. 下一步建议

优先执行 INFRA-H01 到 INFRA-H04。完成后再进入 M01/M02 的核心类型、Schema、Manifest 冻结。这样后续 M03-M06 的 Graph、Compiler、Runtime 才有稳定工程底座。

本轮审计结论：需要进一步改进，但应以“加固 M00 质量门禁和基础设施边界”为主，不应扩大功能范围。




