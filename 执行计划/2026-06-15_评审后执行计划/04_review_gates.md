# 04 人工评审门禁

## D0 需求冻结门

进入 P1 前必须确认：

- MVP 用户路径已确认。
- 首个示例工作流已确认。
- 首批插件类型已确认。
- 测试覆盖率目标已确认。

## D1 Core/Schema 门

进入 P2 前必须确认：

- Core Types 可序列化。
- ParameterSet 支持扩展字段。
- Schema Registry 可校验字段。
- Plugin Manifest 示例可加载。

## D2 Graph/Compiler 门

进入 P3 前必须确认：

- Blueprint Graph 可保存加载。
- PinType 可检查非法连接。
- Graph Compiler 可输出 ExecutionPlan。
- 诊断能定位 NodeId/PinId。

## D3 Runtime 门

进入 P4 前必须确认：

- Mock DAG 可执行。
- Runtime 支持失败传播。
- Cache 指纹稳定。
- RunSnapshot 可保存。

## D4 Plugin 门

进入 P5 前必须确认：

- Command Plugin 可运行。
- 插件错误可结构化返回。
- 插件版本进入 RunSnapshot。

## D5 Domain 门

进入 P6 前必须确认：

- ArrivalSet/PressureField/TransferFunction 定义稳定。
- Bellhop-like wrapper 可输出标准结果。
- 信号链路可运行 mock 示例。

## D6 Product 门

进入 P7 前必须确认：

- CLI 可完成 validate/compile/run/report。
- HTML Report 可离线打开。
- Runner API 可被 UI 调用。

## D7 Evolution 门

进入 P8 前必须确认：

- 插件版本锁定稳定。
- Schema 迁移策略明确。
- E2E smoke 可重复运行。
