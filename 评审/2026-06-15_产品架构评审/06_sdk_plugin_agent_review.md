# 06 SDK、插件体系与 AI Agent 拆分审视

## 1. SDK 设计审视

SDK 最大风险不是功能不够，而是边界不稳。建议把 SDK 分为四层：

```text
C ABI
  稳定二进制边界

C++ SDK
  面向 C++ 插件开发者的高级封装

Command SDK
  面向 EXE/Fortran/Matlab 等外部模型

Python Worker SDK
  面向 Python 算法和机器学习组件
```

## 2. 插件类型

| 插件类型 | 首期优先级 | 原因 |
| --- | --- | --- |
| Builtin Node | 高 | 支撑系统自举 |
| Command Plugin | 高 | 最容易接入已有模型 |
| C++ Plugin | 高 | 性能和长期生态 |
| Python Worker | 中 | 需要环境隔离 |
| UI Plugin | 低 | MVP 可暂缓 |

## 3. 插件契约

每个插件必须声明：

- plugin_id。
- version。
- abi_version。
- nodes。
- input_schema。
- output_schema。
- capabilities。
- runtime_requirements。
- cache_policy。
- error_contract。

## 4. AI Agent 拆分审视

当前 M0-M20 方向正确，但需要每个任务更像工程 issue。

Agent 文档必须包含：

```text
目标
上游依赖
允许修改文件
禁止修改文件
关键类
实现步骤
测试矩阵
验收命令
人工评审点
风险
```

## 5. Agent 不应做的事

- 不应自行改变 ABI。
- 不应把跨模块逻辑塞入 util。
- 不应跳过测试。
- 不应删除文档或历史归档。
- 不应把 mock 当正式实现。

## 6. 模块风险分级

| 模块 | 风险 | 评审要求 |
| --- | --- | --- |
| M00 | 中 | 构建与目录 |
| M01 | 高 | 数据契约 |
| M02 | 高 | Schema/Manifest |
| M03 | 中 | 图模型 |
| M04 | 高 | 类型系统 |
| M05 | 高 | 编译器 |
| M06 | 高 | Runtime |
| M10 | 高 | 缓存正确性 |
| M11 | 高 | 复现审计 |
| M19 | 极高 | 热更新 |
| M20 | 中 | 回归体系 |

## 7. 结论

SDK 和 Agent 拆分必须服务于同一个目标：让系统可扩展但不失控。先冻结最小插件契约，再让 Agent 分模块实现。
