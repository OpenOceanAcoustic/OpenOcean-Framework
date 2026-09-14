# 类型化开发入口与剩余字符串接口

基线 Framework `332ba9d`；后续修改位于 `feat/domain-contracts`。用户要求减少通过 string 约定语义的传参，优先提供 OOP/函数式开发入口。本次先完成 SDK 声明层的加法改造，未宣称全仓强类型迁移完成。

## 已实现

- `plugin/typed_port.hpp` 提供 `InputPort<T>`、`OutputPort<T>`，声明一次稳定名称与可扩展角色后，调用方传端口对象。方向和数据类型在 C++ 类型中，构造不允许空 ID。
- `SdkNodeBuilder.input(port)` / `output(port)` 复用原有 `input<T>(id, role)` / `output<T>(id, role)`，通过 ContractTraits 取得 schema/闭包，保留原 wire 编码；没有新运行执行器。
- Python `Node.from_callable` 支持普通函数、已绑定方法、带类型注解的 callable 实例。`parameters=Options` 按精确注册类型识别一次模型选项，不把它变成数据端口；缺失、重复、未注册或无法解析的注解明确报错。
- 函数绑定只生成声明，不调用函数、持有对象运行状态或替代受管 worker。输入名是稳定端口 ID，返回值是 `result` 端口；语义角色、多结果及接口别名使用现有显式类型 Builder，不从变量名猜测物理语义。
- 根和文档 AGENTS 加入长期类型化边界规则；C++/Python SDK 文档与根 CONTEXT 更新。

## OOP / 函数式职责

领域值、映射、校验、版本解析和计算宜使用类型化函数。Session、PreparedRun、Process、Lease 等有状态与生命周期的对象负责资源所有权；封闭状态使用现有枚举或 tagged variant。两种风格应在同一数据契约和 Runner 中汇合。

不会仅将 `set(string, string)` 包在一个类里便称为强类型，也不会把一个元数据字典换成函数参数后宣称解耦。运行值、资源句柄和接口描述需要区分；TypedPort 只属于最后一类。

## 仍待迁移的具体入口

| 现有位置 | 当前字符串用途 | 合理的后续类型 |
| --- | --- | --- |
| `contracts/domain_contract.hpp` | package_id、version、digest | PackageId、SemVersion、算法明确的 Digest |
| `plugin/contract_package.hpp` | version_constraint | 解析后的 VersionRequirement / 约束对象，字符串仅作外部输入 |
| `app/openocean_engine.hpp` | session/run/node/pin ID | 独立身份类型与端点引用，避免同类型参数互换 |
| `app/openocean_engine.hpp` | 连接 status、activation_mode 等 | 复用对应领域枚举，序列化边界转换 |
| `python/python_worker.hpp` | transport/framing/kind、复合 executor key | 封闭枚举与结构化 ExecutorKey，保留兼容协议文本 |
| SDK schema/port roles | 可扩展身份与插件定义名称 | 声明处注册一次并传对象；不能固定为全局海洋枚举 |

上述 API 的完整迁移尚未实现。尤其强类型 ID 不等于访问授权或生命周期有效性，运行时仍需验证归属、revision 和租约。

## 编译和静态证据

- `cmake --build build/decouple-integration --target openocean_plugin_package openocean_sdk_bundle -j 4`：编译/SDK 导出；日志 `build/typed-interface-build.log`、`build/typed-interface-sdk-stage.log`。
- 仓外 SDK + 已生成 Marine 类型消费者编译链接，目录 `build/typed-consumer`；日志 `build/typed-consumer-{configure,build}.log`。消费者程序未执行。
- `test_domain_contract.cpp` 以 C++20 / `-Wall -Wextra -Werror -fsyntax-only` 编译，包括方向拒绝与不同 payload 类型不可互换的 static_assert。
- `python3 -m compileall -q sdk/python`：SDK 与回归源码语法编译。
- `check_modules.py`：12 模块、0 所有权/依赖违规。修改 C++ 使用 clang-format18；`git diff --check`。

新增回归覆盖 typed/legacy manifest 一致性、空端口名、函数/方法/对象声明一致性、参数不进入输入、依赖锁不变、错误 Options 和未解析注解。**测试执行、E2E、压力均暂缓/未运行**；编译不证明这些运行断言已通过。状态仍 Implementing，不标记 Verified 或 Production Closed。
