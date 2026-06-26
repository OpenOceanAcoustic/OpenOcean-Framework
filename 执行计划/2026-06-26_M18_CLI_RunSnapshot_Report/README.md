# M18 CLI 与 RunSnapshot 报告读取实施计划

日期：2026-06-26

目标代码仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`

## 1. 结论

M18 当前主线以 M16/M17 收口报告为准：实现产品级 CLI 入口与 RunSnapshot 报告读取闭环。

旧版 `M18_react_flow_cpp_integration.md` 不作为当前 M18 实施主线，只保留为后续 UI/React Flow 集成参考。

## 2. 设计边界

- CLI 只能通过 `openocean::api::Runner` 验证、编译和运行图。
- 报告事实来源只能是 `RunSnapshot`。
- M18 不引入 YAML payload/runtime。
- M18 不做插件市场、动态插件发现、HTTP 服务端或 React Flow UI。
- 示例执行器只用于 M18 最小联通验证；真实算法插件装载留给后续节点。

## 3. 功能切片

### M18.1 CLI 入口

新增 `openocean_cli` 可执行文件，提供：

- `validate <graph.json>`
- `run <graph.json> --snapshot <path>`
- `report <snapshot.json> --html <path>`

CLI 输出稳定 JSON 摘要，命令行错误写入 stderr。

### M18.2 Runner 串联

- `validate` 调 `Runner::compile()`。
- `run` 调 `Runner::run()`。
- CLI 不直接调用 `GraphCompiler` + `DAGExecutor` 拼第二条运行链。

### M18.3 HTML 报告

新增只读 HTML report renderer。

报告展示：

- run metadata。
- outcome。
- diagnostics。
- node execution records。
- cache records。
- input/output digests。
- snapshot attributes。

所有来自 snapshot 的文本必须 HTML escape。

### M18.4 验收闭环

- 使用最小 1+1=2 示例图跑通 CLI。
- 生成 RunSnapshot。
- 由 RunSnapshot 生成离线 HTML。
- 回归 M16 edge-level mapping 进入 snapshot/cache provenance。

## 4. 测试计划

- CLI 参数错误：缺命令、未知命令、缺文件、缺必要参数。
- `validate`：合法图成功，非法图失败并输出 diagnostics。
- `run`：示例执行器跑通 1+1=2，未知 executor 明确失败。
- `report`：真实 snapshot 生成 HTML，恶意字符串被转义，坏 snapshot 失败。
- 回归：M17 Runner API 原有测试继续通过。

验收命令：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "runner|snapshot|cli|report" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

## 5. 完成标准

- 新增功能覆盖率目标 95% 以上。
- 新增单元测试覆盖目标 100%。
- CLI、Runner、RunSnapshot、HTML report 形成可审计闭环。
- M18 不产生绕过 Runner 的执行入口。

## 6. 2026-06-26 实施记录

已实现：

- `openocean_cli` 可执行入口。
- `openocean::cli::run()` 公共 CLI 入口。
- `validate` / `run` / `report` 三个命令。
- `openocean::report::HtmlReportBuilder` 离线 HTML renderer。
- CLI 最小示例 executor registry，用于 M18 1+1=2 与 M16 mapping smoke。
- CLI 文件读取大小限制、regular file 检查、输出父目录检查。
- HTML report 全字段 escape，禁止把 snapshot 文本直接写入 HTML。

验收结果：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_cli" --output-on-failure
ctest --preset gcc-debug --output-on-failure
cmake --build --preset gcc-coverage
ctest --test-dir build/gcc-coverage --output-on-failure
git diff --check
```

结果摘要：

- Debug 全量 CTest：49/49 通过。
- Coverage 构建目录 CTest：49/49 通过。
- M18 新增 `cli.cpp` gcov 行覆盖率：95.75%。
- M18 新增 `html_report.cpp` gcov 行覆盖率：99.14%。
- `cmake --build --preset gcc-coverage --target coverage` 中 genhtml 阶段在本机工具超时窗口内未完成；本次不提交 build 目录 HTML 覆盖率报告。
