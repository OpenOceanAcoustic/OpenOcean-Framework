# M00-M05 宽量测试可视化报告

日期：2026-06-18  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
报告入口：[`index.html`](index.html)

## 测试命令

```powershell
ctest --test-dir build -C Debug --output-on-failure --timeout 60
```

## 测试结论

- CTest 注册测试：37 项。
- 通过：37 项。
- 失败：0 项。
- 总耗时：2.33 秒。
- 结论：M00-M05 当前宽量测试通过；M05 Graph Compiler 已纳入全量测试。

说明：本报告统计的是测试案例覆盖与执行结果覆盖；未启用 lcov/gcov 代码行覆盖率。

