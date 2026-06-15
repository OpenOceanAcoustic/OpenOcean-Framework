# 03 AI Agent 执行队列

## 1. 执行规则

Agent 每次只领取一个模块，不允许跨阶段大范围修改。

每个任务必须输出：

- 修改文件清单。
- 新增测试清单。
- 验收命令。
- 未覆盖风险。
- 是否需要人工评审。

## 2. 第一批任务

| 优先级 | 任务 | 模块 | Agent 可独立做 | 人工评审 |
| --- | --- | --- | --- | --- |
| P0-1 | 工程骨架 | M00 | 是 | 轻量 |
| P1-1 | Core Datatypes | M01 | 是 | 必须 |
| P1-2 | Schema/Manifest | M02 | 部分 | 必须 |
| P2-1 | Blueprint Graph | M03 | 是 | 中等 |
| P2-2 | Pin Type System | M04 | 部分 | 必须 |
| P2-3 | Graph Compiler | M05 | 部分 | 必须 |

## 3. 第二批任务

| 优先级 | 任务 | 模块 | Agent 可独立做 | 人工评审 |
| --- | --- | --- | --- | --- |
| P3-1 | DAG Runtime | M06 | 部分 | 必须 |
| P3-2 | Cache Fingerprint | M10 | 部分 | 必须 |
| P3-3 | RunSnapshot | M11 | 部分 | 必须 |
| P4-1 | Builtin Nodes | M07 | 是 | 中等 |
| P4-2 | Command Runtime | M08 | 是 | 中等 |
| P4-3 | Python Worker Bridge | M09 | 部分 | 中等 |

## 4. 暂缓任务

暂缓到核心契约稳定之后：

- M18 React Flow UI。
- M19 Hot Reload。
- M20 Full E2E。

## 5. Agent 禁止事项

- 禁止删除归档目录。
- 禁止自行改变 C ABI。
- 禁止绕开 Schema 和 PinType。
- 禁止把跨模块逻辑塞进 `util`。
- 禁止无测试提交核心逻辑。
- 禁止在主进程嵌入 Python 作为默认路径。

## 6. 每个 Agent 任务模板

```text
任务名称：
目标模块：
上游依赖：
允许修改：
禁止修改：
新增类：
新增测试：
验收命令：
人工评审点：
风险：
```
