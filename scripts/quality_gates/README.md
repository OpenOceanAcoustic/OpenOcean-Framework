# OpenOcean 质量门禁体系

> 工业级 C++ 基础设施层自动化质量保障系统

## 门禁层级

| 层级 | 触发时机 | 耗时 | 内容 |
|------|---------|------|------|
| **L0** 快速门禁 | `git commit` (pre-commit hook) | ~30s | 格式化 + 边界 + 编译 |
| **L1** 标准门禁 | `git push` (CI) | ~60s | L0 + 单元测试 |
| **L2** 全量门禁 | PR / 合并前 (CI) | ~5min | L1 + 静态分析 + 压力 + Sanitizer |

## 六道门禁

| 编号 | 门禁 | 工具 | 说明 |
|------|------|------|------|
| **G1** | 代码格式化 | clang-format | 基于 Google Style 的项目配置 |
| **G2** | 静态分析 | clang-tidy + cppcheck | 缺陷检测、性能提示、跨平台检查 |
| **G3** | 架构边界 | 自定义 Python | 依赖方向、命名规范、循环依赖 |
| **G4** | 编译检查 | CMake + GCC/MSVC | `-Wall -Wextra -Werror` |
| **G5** | 单元测试 | Catch2 + CTest | smoke / unit 标签 |
| **G6** | 运行时检查 | ASan + UBSan | 内存错误 + 未定义行为 |

## 使用方式

### 本地开发

```bash
# 快速检查（pre-commit 级别）
python scripts/quality_gates/run_all_gates.py --level L0

# 标准检查（push 前）
python scripts/quality_gates/run_all_gates.py --level L1

# 全量检查（PR 前）
python scripts/quality_gates/run_all_gates.py --level L2 --json --output report.json

# 单独运行某个门禁
python scripts/quality_gates/run_format_check.py        # G1
python scripts/quality_gates/run_static_analysis.py      # G2
python scripts/quality_gates/run_boundary_check.py       # G3
```

### Git Hooks

```bash
# 安装 pre-commit hook
cp scripts/pre-commit .git/hooks/pre-commit
chmod +x .git/hooks/pre-commit

# 或使用符号链接
ln -s ../../scripts/pre-commit .git/hooks/pre-commit
```

### CMake 配置

```bash
# CI 快速编译 + 测试
cmake --preset gcc-ci           # 等价于 gcc-release + 测试开启

# 启用 Sanitizer
cmake --preset gcc-asan         # AddressSanitizer
cmake --preset gcc-ubsan        # UndefinedBehaviorSanitizer

# 常规开发
cmake --preset gcc-debug        # Debug + Werror + Tests
```

## 测试体系

| 标签 | 说明 | 默认运行 | 命令 |
|------|------|---------|------|
| `[smoke]` | 冒烟测试（库链接正常） | ✅ | `ctest -L smoke` |
| `[unit]` | 单元测试 | ✅ | `ctest -L unit` |
| `[.stress]` | 压力测试 | ❌ | `-DOPENOCEAN_BUILD_STRESS_TESTS=ON ctest -L stress` |

## 项目规范

- **命名规范**: 阿里 C++ 命名标准（类 PascalCase，文件 snake_case，宏 UPPER_SNAKE_CASE）
- **依赖方向**: base ← diagnostics ← logging; base ← memory/concurrency/resource/cache/hashing; runtime 不向 plugin/ui 暴露
- **编译标准**: C++20，GCC 14.2+，MSVC 2022+，零警告
- **测试框架**: Catch2 v3 + CTest

## 文件索引

```
scripts/quality_gates/
├── README.md                  ← 本文档
├── run_format_check.py        ← G1 代码格式化检查
├── run_static_analysis.py     ← G2 静态分析调度
├── run_boundary_check.py      ← G3 架构边界检查
└── run_all_gates.py           ← 一键门禁总脚本

scripts/
├── pre-commit                 ← Git pre-commit hook
└── check_cpp_boundaries.py    ← 旧版边界检查（保留兼容）

cpp/
├── .clang-format              ← 格式化配置
├── .clang-tidy                ← 静态分析配置
├── CMakePresets.json          ← CMake 预设（含 CI）
└── cmake/
    ├── OpenOceanOptions.cmake
    ├── OpenOceanCompilerSettings.cmake
    └── OpenOceanTestSettings.cmake

.github/workflows/
└── quality_gate.yml           ← GitHub Actions CI 流水线
```


## 修复版本覆盖率

Linux CI 固定 gcovr 8.6，采集整个 `gcc-coverage` 构建目录，包括只有 gcno、尚未运行的编译单元。
不排除异常分支、不可达分支或历史源码中的覆盖率排除标记。原始 `coverage.json` 保留函数实例和
基本块身份，`check_coverage.py --gcovr` 按物理源码行计数，并分别计入各实例的分支。生成的
HTML/summary 按 gcovr 的函数实例统计，行分母可能与物理行门禁不同。

```sh
cmake --preset gcc-coverage
cmake --build --preset gcc-coverage
cmake --build --preset gcc-coverage --target coverage_reset
ctest --test-dir build/gcc-coverage --output-on-failure
cmake --build --preset gcc-coverage --target coverage
python3 scripts/quality_gates/check_coverage.py \
  --base f5709ce526e4bbf60a57e85e5e9551e804e237de \
  --gcovr build/gcc-coverage/coverage.json \
  --report build/gcc-coverage/coverage-gate.json
```

测试和采集必须来自同一干净提交。门禁保持修改行 95%、修改分支 90%、关键链行 90%；
低于门槛即失败。`--lcov` 仍可读取旧采集器的报告，包括 LCOV 2.x 的 `e` 异常基本块标记。
严格检查汇总与逐行记录一致性，不能用修正汇总或忽略 merge 错误制造通过。gcovr 原生 JSON
避免 LCOV 中间读取器的模板分支冲突，以及 gcovr LCOV 导出器的函数起始行/行汇总不一致。
真实 GCC fixture 验证未执行编译单元仍以零命中进入分母。
