# 04 工程原理、技术栈与开发流程重审

## 1. 工程原理审视

原工程原理强调 DAG、插件化、低代码和 SDK，这些方向成立。但更准确的表述应是：

```text
用户用 Blueprint 表达意图
系统用 Compiler 约束意图
Runtime 用 DAG 执行可调度部分
Provenance 记录事实
SDK 扩展能力
```

DAG 不是用户产品形态，而是执行优化形态。

## 2. 技术栈重审

| 层 | 推荐 | 原因 |
| --- | --- | --- |
| Core | C++20 | 性能、ABI、长期稳定 |
| 构建 | CMake | 跨平台 C++ 标准 |
| 测试 | Catch2/GoogleTest | C++ 单元测试成熟 |
| Schema | JSON Schema/自定义轻量 Schema | 插件声明与 UI 表单 |
| UI | React + React Flow | 蓝图编辑效率高 |
| API | 本地 HTTP/gRPC/进程内 Runner | UI/CLI 共享 |
| Python | 独立 Worker | 避免包冲突 |
| 报告 | 静态 HTML | 科研归档和离线审阅 |

## 3. 开发流程重审

推荐流程：

```text
文档冻结
  -> Schema/API 设计
  -> 单元测试用例
  -> C++ Core 实现
  -> Compiler/Runtime 实现
  -> CLI smoke
  -> UI 接入
  -> E2E 回归
```

不要：

```text
先做 UI 页面
  -> 再补后端
  -> 再发现 Schema 不稳
```

## 4. 工程门禁

| 门禁 | 要求 |
| --- | --- |
| Build | CMake clean build 通过 |
| Unit Test | 核心模块覆盖率目标 95% |
| ABI | C ABI 变更必须记录 |
| Schema | Schema 变更必须有迁移说明 |
| Cache | 指纹字段变更必须有测试 |
| Provenance | RunSnapshot 字段变更必须有版本 |
| Docs | 模块文档与实现同步 |

## 5. 技术债预警

高风险技术债：

- `util` 目录膨胀。
- 插件直接包含内部头文件。
- UI 复制后端类型规则。
- Python 依赖进入主进程。
- 缓存指纹遗漏插件版本。
- RunSnapshot 只记录结果不记录输入。

## 6. 结论

技术栈选择合理，但开发流程必须改为契约先行。核心顺序应是 Schema、Graph、Compiler、Runtime、Snapshot，再做 UI 和更多模型。
