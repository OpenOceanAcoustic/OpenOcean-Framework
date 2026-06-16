#!/usr/bin/env python3
"""
架构边界检查（旧版入口，已增强）。
→ 请使用新版: python scripts/quality_gates/run_boundary_check.py

设计评审 §15 规定的依赖方向:
  base <- diagnostics <- logging
  base <- memory / concurrency / resource / cache
  base <- runtime
  runtime -> memory / concurrency / resource / cache / diagnostics

禁止: memory、concurrency、base 反向依赖 Runtime、Plugin 或 UI。

新版增加: 循环依赖检测、文件/目录/宏命名检查。

用法: python scripts/check_cpp_boundaries.py [cpp_dir]
"""
import sys, os, re
from pathlib import Path

CPP_DIR = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent.parent / "cpp"
INCLUDE = CPP_DIR / "include" / "openocean"

# -------- 规则定义 --------
# 每个模块: (允许的依赖模块集合, None=无限制)
RULES = {
    "base":          set(),           # 无依赖
    "diagnostics":   {"base"},
    "logging":       {"base", "diagnostics"},
    "memory":        {"base"},
    "concurrency":   {"base"},
    "resource":      {"base"},
    "hashing":       {"base"},
    "cache":         {"base", "hashing", "resource"},  # 需要 AtomicFileWriter
    "runtime":       {"base", "diagnostics", "logging", "memory",
                       "concurrency", "resource", "cache", "hashing"},
}

# 需要检查的 include 目录
MODULES = list(RULES.keys())

# ---- 检查逻辑 ----
violations = 0

def module_of(path: Path) -> str:
    """从路径提取模块名 (如 include/openocean/memory/xxx.hpp -> memory)"""
    parts = path.parts
    try:
        idx = parts.index("openocean")
        return parts[idx + 1]
    except (ValueError, IndexError):
        return ""

def include_module(include_line: str) -> str:
    """从 #include 行提取被引用的模块名"""
    m = re.search(r'#include\s+["<]openocean/([^/"]+)', include_line)
    return m.group(1) if m else ""

for mod in MODULES:
    mod_dir = INCLUDE / mod
    if not mod_dir.exists():
        continue
    allowed = RULES.get(mod, set())

    for hpp in mod_dir.rglob("*.hpp"):
        lines = hpp.read_text(encoding="utf-8", errors="replace").splitlines()
        for i, line in enumerate(lines, 1):
            dep = include_module(line)
            if not dep or dep == mod:
                continue
            if dep not in RULES:
                # 非基础设施模块 (如 plugin、ui、core、algorithms)
                print(f"BOUNDARY VIOLATION: {hpp.relative_to(CPP_DIR)}:{i}")
                print(f"  '#include <openocean/{dep}/...>'")
                print(f"  模块 '{mod}' 依赖了非基础设施模块 '{dep}'")
                print(f"  允许依赖: {sorted(allowed) if allowed else '(无)'}")
                violations += 1
            elif dep not in allowed:
                print(f"BOUNDARY VIOLATION: {hpp.relative_to(CPP_DIR)}:{i}")
                print(f"  '#include <openocean/{dep}/...>'")
                print(f"  模块 '{mod}' 依赖了 '{dep}'，但只允许: {sorted(allowed)}")
                violations += 1

if violations:
    print(f"\n{violations} 个架构边界违规。")
    sys.exit(1)
else:
    print(f"✅ 架构边界检查通过 ({len(MODULES)} 个模块，0 违规)")
    sys.exit(0)
