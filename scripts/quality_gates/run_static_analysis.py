#!/usr/bin/env python3
"""
门禁 G2: 静态分析检查（clang-tidy + cppcheck 双引擎调度）

策略:
  - clang-tidy: 基于 compile_commands.json 运行，检查类型安全、缺陷模式
  - cppcheck:  独立运行，无需编译数据库，检查未定义行为、内存泄漏
  - 两个工具如有任一可用则运行，都不可用时跳过

用法:
    python scripts/quality_gates/run_static_analysis.py [--cpp-dir <dir>] [--build-dir <dir>] [--json]

返回码:
    0 — 全部通过
    1 — 存在静态分析告警
    2 — 两个工具都未安装（跳过）
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

# Windows GBK 编码兼容：强制 stdout 使用 UTF-8
if hasattr(sys.stdout, 'reconfigure'):
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass


def find_tool(name: str, candidates: List[str]) -> Optional[str]:
    """查找可执行工具。"""
    for c in candidates:
        try:
            subprocess.run([c, "--version"], capture_output=True, check=True)
            return c
        except (FileNotFoundError, subprocess.CalledProcessError):
            continue
    return None


def run_clang_tidy(cpp_dir: Path, build_dir: Path) -> Tuple[str, List[str], int]:
    """运行 clang-tidy 检查。
    返回 (status, warnings_list, exit_code).
    """
    tidy = find_tool("clang-tidy", [
        "clang-tidy", "clang-tidy.exe",
        "clang-tidy-18", "clang-tidy-17", "clang-tidy-16", "clang-tidy-15",
    ])

    if not tidy:
        return "skipped", ["clang-tidy 未安装"], 0

    compile_db = build_dir / "compile_commands.json"
    if not compile_db.exists():
        return "skipped", [f"compile_commands.json 不存在（{build_dir}），请运行: cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON"], 0

    # 收集源文件（排除 third-party 和 tests）
    source_files = []
    for ext in [".cpp"]:
        for f in cpp_dir.rglob(f"*{ext}"):
            rel = str(f.relative_to(cpp_dir)).replace("\\", "/")
            if not any(rel.startswith(p) for p in ("third-party/", "build/", "build-", "tests/")):
                source_files.append(f)

    print(f"\n  clang-tidy 检查 {len(source_files)} 个源文件...")

    warnings = []
    for f in source_files:
        try:
            result = subprocess.run(
                [tidy, "-p", str(build_dir), "--quiet", str(f)],
                capture_output=True, text=True, timeout=60
            )
            if result.returncode != 0 and result.stdout.strip():
                lines = result.stdout.strip().split("\n")
                for line in lines:
                    if "warning:" in line or "error:" in line:
                        rel = f.relative_to(cpp_dir)
                        warnings.append(f"{rel}: {line.strip()}")
        except subprocess.TimeoutExpired:
            warnings.append(f"{f.relative_to(cpp_dir)}: TIMEOUT (60s)")
        except Exception as e:
            warnings.append(f"{f.relative_to(cpp_dir)}: ERROR: {e}")

    if warnings:
        return "failed", warnings, 1
    return "passed", [], 0


def run_cppcheck(cpp_dir: Path) -> Tuple[str, List[str], int]:
    """运行 cppcheck 检查。
    返回 (status, warnings_list, exit_code).
    """
    cppcheck = find_tool("cppcheck", ["cppcheck", "cppcheck.exe"])

    if not cppcheck:
        return "skipped", ["cppcheck 未安装"], 0

    include_dir = cpp_dir / "include"
    src_dir = cpp_dir / "src"

    if not src_dir.exists():
        return "skipped", ["src/ 目录不存在"], 0

    print(f"\n  cppcheck 检查源码...")

    try:
        result = subprocess.run(
            [
                cppcheck,
                "--enable=warning,performance,portability,style",
                "--suppress=missingIncludeSystem",
                "--suppress=unmatchedSuppression",
                "--suppress=unusedFunction",
                "--suppress=noExplicitConstructor",
                f"--include={include_dir}",
                "--inline-suppr",
                "--quiet",
                "--error-exitcode=1",
                str(src_dir),
            ],
            capture_output=True, text=True, timeout=120
        )

        lines = [l.strip() for l in result.stdout.split("\n") if l.strip()]
        # 过滤掉非告警行
        warnings = [l for l in lines if ":" in l and ("error:" in l or "warning:" in l or "style:" in l or "performance:" in l)]

        if result.returncode != 0 or warnings:
            return "failed", warnings, 1
        return "passed", [], 0
    except subprocess.TimeoutExpired:
        return "failed", ["cppcheck 超时 (120s)"], 1
    except Exception as e:
        return "failed", [f"cppcheck 运行错误: {e}"], 1


def main():
    parser = argparse.ArgumentParser(description="门禁 G2: 静态分析检查")
    parser.add_argument("--cpp-dir", default=None, help="C++ 项目根目录")
    parser.add_argument("--build-dir", default=None, help="构建目录（含 compile_commands.json）")
    parser.add_argument("--json", action="store_true", help="输出 JSON 格式结果")
    args = parser.parse_args()

    cpp_dir = Path(args.cpp_dir) if args.cpp_dir else Path(__file__).parent.parent.parent / "cpp"
    build_dir = Path(args.build_dir) if args.build_dir else cpp_dir / "build"

    print(f"🔍 门禁 G2: 静态分析检查")
    print(f"   源码目录: {cpp_dir}")
    print(f"   构建目录: {build_dir}")

    results: Dict[str, dict] = {}
    overall_status = "passed"
    all_warnings: List[str] = []

    # --- clang-tidy ---
    tidy_status, tidy_warnings, tidy_rc = run_clang_tidy(cpp_dir, build_dir)
    results["clang-tidy"] = {"status": tidy_status, "warnings": tidy_warnings}
    if tidy_status == "failed":
        overall_status = "failed"
        all_warnings.extend(tidy_warnings)

    # --- cppcheck ---
    cppcheck_status, cppcheck_warnings, cppcheck_rc = run_cppcheck(cpp_dir)
    results["cppcheck"] = {"status": cppcheck_status, "warnings": cppcheck_warnings}
    if cppcheck_status == "failed":
        overall_status = "failed"
        all_warnings.extend(cppcheck_warnings)

    # --- 汇总 ---
    both_skipped = (results["clang-tidy"]["status"] == "skipped" and
                    results["cppcheck"]["status"] == "skipped")

    print(f"\n  --- 汇总 ---")
    print(f"  clang-tidy: {results['clang-tidy']['status']} ({len(results['clang-tidy']['warnings'])} 条)")
    print(f"  cppcheck:   {results['cppcheck']['status']} ({len(results['cppcheck']['warnings'])} 条)")

    if both_skipped:
        print(f"\n  ⚠️  clang-tidy 与 cppcheck 均未安装 — 跳过静态分析")
        if args.json:
            print(json.dumps({"status": "skipped", "reason": "clang-tidy 和 cppcheck 均未安装"}))
        sys.exit(2)
    elif overall_status == "failed":
        print(f"\n  ❌ 发现 {len(all_warnings)} 条静态分析告警")
        for w in all_warnings[:50]:  # 最多显示 50 条
            print(f"    {w}")
        if len(all_warnings) > 50:
            print(f"    ... 还有 {len(all_warnings) - 50} 条")
        if args.json:
            print(json.dumps({"status": "failed", "warnings": len(all_warnings), "details": all_warnings[:100]}))
        sys.exit(1)
    else:
        print(f"\n  ✅ 静态分析通过")
        if args.json:
            print(json.dumps({"status": "passed", "clang_tidy": results["clang-tidy"]["status"], "cppcheck": results["cppcheck"]["status"]}))
        sys.exit(0)


if __name__ == "__main__":
    main()
