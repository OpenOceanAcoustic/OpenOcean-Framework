# M09 Python Worker Bridge

## 1. 模块目标

在 C++ 主框架中隔离接入 Python 插件，解决包冲突、环境选择、大数组传输和结构化错误。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M06, M08

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Python 不嵌入主进程；每个插件声明环境；通信协议必须版本化；大数组不能强制 JSON 化。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/python/*.hpp
- cpp/src/python/*.cpp
- cpp/tests/python/*.cpp
- python_worker/openocean_worker/*

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- python::PythonWorkerSpec
- python::PythonWorkerBridge
- python::PythonEnvResolver
- python::PythonProcess
- python::PythonMessage
- python::PythonResult
- python::PythonError

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Python 不嵌入主进程；每个插件声明环境；通信协议必须版本化；大数组不能强制 JSON 化。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 定义 WorkerSpec
1. 实现环境解析
1. 实现 JSON-RPC 或 stdin/stdout 协议
1. 实现错误映射
1. 实现大数组临时文件协议
1. 实现 worker 心跳

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 两个冲突环境 mock
- worker 崩溃
- 协议版本不匹配
- 大数组传输
- 超时取消

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 两个依赖冲突的 Python 插件可并行运行且互不污染

验收时需要同时检查代码、测试、示例和文档。若模块只实现了 happy path，不视为完成。

## 12. Agent 交付物

- 新增或修改的头文件。
- 新增或修改的源文件。
- 单元测试文件。
- 必要的 mock、testdata 或 example。
- 更新后的 CMake target。
- 更新后的文档或 README。
- 验收命令输出摘要。

## 13. 风险与评审关注点

Python 环境管理是高风险点，应把失败信息做得非常清楚。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-18 固定数据契约与 SDK/UI 转译补充

Python Worker 可以使用 Python dataclass、pydantic model 或 dict 作为开发者体验层，但跨进程协议和 Runtime 边界必须落到 Canonical Data Contract。

新增约束：

- Python 插件输入输出必须声明 schema id、contract version 和 adapter id。
- Python 私有类型必须由 worker adapter 转成 canonical contract 后再返回 C++ Runtime。
- 大数组可走临时文件、共享内存或二进制块协议，但元数据仍必须通过 Schema/PinType 校验。
- Python dict、kwargs 只能作为扩展域或 adapter 内部实现，不得替代 Source/Environment/PropagationProduct/Receiver/Signal/Result 主契约。
- Worker 错误必须映射为结构化 Diagnostic，并保留 node、pin、field_path 或 adapter_id。
