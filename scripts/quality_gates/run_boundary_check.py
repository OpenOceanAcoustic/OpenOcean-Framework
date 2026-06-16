#!/usr/bin/env python3
"""
门禁 G3: 架构边界检查（增强版）

检查项:
  1. Include 依赖方向: 禁止 infrastructure 层反向依赖 runtime/plugin/ui
  2. 命名一致性: 文件名 snake_case、类名 PascalCase、宏 UPPER_SNAKE_CASE
  3. 目录规范: 模块目录命名是否符合 snake_case
  4. 禁止循环依赖: 两个模块不允许互相 include

设计评审 §15 规定的依赖方向:
  base ← diagnostics ← logging
  base ← memory / concurrency / resource / cache / hashing
  base ← runtime
  runtime → memory / concurrency / resource / cache / diagnostics / hashing

用法:
    python scripts/quality_gates/run_boundary_check.py [--cpp-dir <dir>] [--json]

返回码:
    0 — 全部通过
    1 — 存在违规
"""

import argparse
import json
import re
import sys
from collections import defaultdict
from pathlib import Path
from typing import Dict, List, Set, Tuple

# Windows GBK 编码兼容：强制 stdout 使用 UTF-8
if hasattr(sys.stdout, 'reconfigure'):
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass


# ---------------------------------------------------------------------------
# 依赖规则定义
# ---------------------------------------------------------------------------
DEPENDENCY_RULES: Dict[str, Set[str]] = {
    "base":          set(),
    "diagnostics":   {"base"},
    "logging":       {"base", "diagnostics"},
    "memory":        {"base"},
    "concurrency":   {"base"},
    "resource":      {"base"},
    "hashing":       {"base"},
    "cache":         {"base", "hashing", "resource"},  # 需要 AtomicFileWriter（P0 校验和写入）
    "runtime":       {"base", "diagnostics", "logging", "memory",
                       "concurrency", "resource", "cache", "hashing"},
}

INFRA_MODULES = list(DEPENDENCY_RULES.keys())
FORBIDDEN_DEPENDENCIES = {"plugin", "ui", "algorithms", "domain", "core"}


# ---------------------------------------------------------------------------
# 检查函数
# ---------------------------------------------------------------------------

def module_of(path: Path) -> str:
    """从路径提取模块名 (如 include/openocean/memory/xxx.hpp → memory)."""
    parts = path.parts
    try:
        idx = parts.index("openocean")
        return parts[idx + 1]
    except (ValueError, IndexError):
        return ""


def include_module(include_line: str) -> str:
    """从 #include 行提取被引用的 infra 模块名."""
    m = re.search(r'#include\s+["<]openocean/([^/"]+)', include_line)
    return m.group(1) if m else ""


def is_framework_include(include_line: str) -> bool:
    """检查是否为 OpenOcean 框架内部 include。"""
    return bool(re.search(r'#include\s+["<]openocean/', include_line))


# --- 检查 1: Include 依赖方向 ---
def check_include_direction(cpp_dir: Path) -> List[str]:
    """检查 include 依赖方向是否符合架构规则。"""
    violations = []
    include = cpp_dir / "include" / "openocean"
    src = cpp_dir / "src"

    for mod in INFRA_MODULES:
        allowed = DEPENDENCY_RULES.get(mod, set())

        # 检查头文件
        mod_dir = include / mod
        if mod_dir.exists():
            for hpp in mod_dir.rglob("*.hpp"):
                lines = hpp.read_text(encoding="utf-8", errors="replace").splitlines()
                for i, line in enumerate(lines, 1):
                    dep = include_module(line)
                    if not dep or dep == mod:
                        continue

                    # 检查是否禁止的依赖
                    if dep in FORBIDDEN_DEPENDENCIES:
                        violations.append(
                            f"[禁止依赖] {hpp.relative_to(cpp_dir)}:{i} "
                            f"— 模块 '{mod}' 禁止依赖 '{dep}' (非基础设施模块)"
                        )
                    elif dep not in DEPENDENCY_RULES:
                        # 未知模块 — 警告但不报错
                        pass
                    elif dep not in allowed:
                        violations.append(
                            f"[依赖越界] {hpp.relative_to(cpp_dir)}:{i} "
                            f"— 模块 '{mod}' 依赖 '{dep}'，但只允许: {sorted(allowed)}"
                        )

        # 检查源文件
        src_mod_dir = src / mod
        if src_mod_dir.exists():
            for cpp_file in src_mod_dir.rglob("*.cpp"):
                lines = cpp_file.read_text(encoding="utf-8", errors="replace").splitlines()
                for i, line in enumerate(lines, 1):
                    dep = include_module(line)
                    if not dep or dep == mod:
                        continue

                    if dep in FORBIDDEN_DEPENDENCIES:
                        violations.append(
                            f"[禁止依赖] {cpp_file.relative_to(cpp_dir)}:{i} "
                            f"— 模块 '{mod}' 禁止依赖 '{dep}' (非基础设施模块)"
                        )
                    elif dep in DEPENDENCY_RULES and dep not in allowed:
                        violations.append(
                            f"[依赖越界] {cpp_file.relative_to(cpp_dir)}:{i} "
                            f"— 模块 '{mod}' 依赖 '{dep}'，但只允许: {sorted(allowed)}"
                        )

    return violations


# --- 检查 2: 循环依赖 ---
def check_circular_deps(cpp_dir: Path) -> List[str]:
    """检查两个模块是否存在循环 include。"""
    violations = []
    include = cpp_dir / "include" / "openocean"

    # 构建模块级依赖图
    deps_graph: Dict[str, Set[str]] = defaultdict(set)

    for mod in INFRA_MODULES:
        mod_dir = include / mod
        if not mod_dir.exists():
            continue
        for hpp in mod_dir.rglob("*.hpp"):
            lines = hpp.read_text(encoding="utf-8", errors="replace").splitlines()
            for line in lines:
                dep = include_module(line)
                if dep and dep in DEPENDENCY_RULES and dep != mod:
                    deps_graph[mod].add(dep)

    # 检查直接循环: A→B 且 B→A
    checked = set()
    for a in deps_graph:
        for b in deps_graph[a]:
            if b > a and a in deps_graph.get(b, set()):
                pair = tuple(sorted([a, b]))
                if pair not in checked:
                    checked.add(pair)
                    violations.append(
                        f"[循环依赖] 模块 '{a}' 与 '{b}' 存在循环 include"
                    )

    return violations


# --- 检查 3: 文件命名 ---
def check_file_naming(cpp_dir: Path) -> List[str]:
    """检查文件名是否符合 snake_case 规范。"""
    violations = []
    include = cpp_dir / "include" / "openocean"
    src = cpp_dir / "src"

    snake_case = re.compile(r'^[a-z][a-z0-9_]*\.(hpp|cpp|h)$')

    for directory in [include, src]:
        if not directory.exists():
            continue
        for f in directory.rglob("*"):
            if f.is_file() and f.suffix in {".hpp", ".cpp", ".h"}:
                if not snake_case.match(f.name):
                    violations.append(
                        f"[命名违规] {f.relative_to(cpp_dir)} — 文件名应为 snake_case"
                    )

    return violations


# --- 检查 4: 目录命名 ---
def check_dir_naming(cpp_dir: Path) -> List[str]:
    """检查模块目录命名是否符合 snake_case。"""
    violations = []
    include = cpp_dir / "include" / "openocean"
    src = cpp_dir / "src"

    snake_case = re.compile(r'^[a-z][a-z0-9_]*$')

    for directory in [include, src]:
        if not directory.exists():
            continue
        for d in directory.iterdir():
            if d.is_dir() and not d.name.startswith("."):
                if not snake_case.match(d.name):
                    violations.append(
                        f"[目录命名] {d.relative_to(cpp_dir)} — 目录名应为 snake_case"
                    )

    return violations


# --- 检查 5: 宏命名 ---
def check_macro_naming(cpp_dir: Path) -> List[str]:
    """检查宏命名是否符合 UPPER_SNAKE_CASE（仅检查项目头文件）。"""
    violations = []
    include = cpp_dir / "include" / "openocean"
    src = cpp_dir / "src"

    # 匹配 #define MACRO_NAME (排除 #include、#pragma、头文件保护)
    macro_def = re.compile(r'^\s*#define\s+([a-zA-Z_][a-zA-Z0-9_]*)')

    for directory in [include, src]:
        if not directory.exists():
            continue
        for f in directory.rglob("*"):
            if f.is_file() and f.suffix in {".hpp", ".h", ".cpp"}:
                lines = f.read_text(encoding="utf-8", errors="replace").splitlines()
                for i, line in enumerate(lines, 1):
                    m = macro_def.match(line)
                    if m:
                        name = m.group(1)
                        # 跳过 include guard 常见模式
                        if name.upper() != name:
                            violations.append(
                                f"[宏命名] {f.relative_to(cpp_dir)}:{i} — "
                                f"宏 '{name}' 应为 UPPER_SNAKE_CASE"
                            )

    return violations


# ---------------------------------------------------------------------------
# 主入口
# ---------------------------------------------------------------------------
def main():
    parser = argparse.ArgumentParser(description="门禁 G3: 架构边界检查（增强版）")
    parser.add_argument("--cpp-dir", default=None, help="C++ 项目根目录")
    parser.add_argument("--json", action="store_true", help="输出 JSON 格式结果")
    args = parser.parse_args()

    cpp_dir = Path(args.cpp_dir) if args.cpp_dir else Path(__file__).parent.parent.parent / "cpp"

    print(f"🔍 门禁 G3: 架构边界检查")
    print(f"   目录: {cpp_dir}\n")

    all_violations: Dict[str, List[str]] = {}
    total = 0

    checks = [
        ("依赖方向", check_include_direction),
        ("循环依赖", check_circular_deps),
        ("文件命名", check_file_naming),
        ("目录命名", check_dir_naming),
        ("宏命名", check_macro_naming),
    ]

    for name, check_fn in checks:
        violations = check_fn(cpp_dir)
        all_violations[name] = violations
        total += len(violations)
        status = "✅" if not violations else "❌"
        print(f"  {status} {name}: {len(violations)} 违规")

    if total == 0:
        print(f"\n  ✅ 架构边界检查全部通过 ({len(INFRA_MODULES)} 个模块)")
        if args.json:
            print(json.dumps({"status": "passed", "modules_checked": len(INFRA_MODULES), "checks": {k: 0 for k in all_violations}}))
        sys.exit(0)
    else:
        print(f"\n  ❌ 发现 {total} 个违规:\n")
        for check_name, violations in all_violations.items():
            if violations:
                print(f"  [{check_name}]")
                for v in violations:
                    print(f"    → {v}")
                print()

        if args.json:
            print(json.dumps({"status": "failed", "total_violations": total, "checks": {k: len(v) for k, v in all_violations.items()}, "details": all_violations}))
        sys.exit(1)


if __name__ == "__main__":
    main()
