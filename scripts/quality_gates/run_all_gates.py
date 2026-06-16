#!/usr/bin/env python3
"""
OpenOcean 一键门禁检查总脚本

按严重性分层执行全部质量门禁，生成 JSON 报告。

门禁层级:
  L0 (快速门禁 — pre-commit, ~5s):
    - G1: clang-format 格式化检查
    - G3: 架构边界检查（轻量版，仅依赖方向）
    - G4: 编译警告检查 (cmake --build with Werror)

  L1 (标准门禁 — CI push, ~60s):
    - L0 全部
    - G3 完整版（依赖方向 + 命名 + 循环依赖）
    - G5: 单元测试 (ctest, 排除 stress)

  L2 (全量门禁 — CI PR/合并, ~5min):
    - L1 全部
    - G2: 静态分析 (clang-tidy + cppcheck)
    - G5 全量 (ctest 含 stress)
    - G6: Sanitizer (ASan + UBSan)

用法:
    python scripts/quality_gates/run_all_gates.py [--level L0|L1|L2] [--json] [--output report.json]

返回码:
    0 — 全部通过
    1 — 存在未通过的门禁
"""

import argparse
import json
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

# Windows GBK 编码兼容：强制 stdout 使用 UTF-8
if hasattr(sys.stdout, 'reconfigure'):
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass


SCRIPT_DIR = Path(__file__).parent
PROJECT_ROOT = SCRIPT_DIR.parent.parent
CPP_DIR = PROJECT_ROOT / "cpp"


def find_build_dir() -> Optional[Path]:
    """自动发现第一个已配置的构建目录。

    CMake Presets 生成的构建目录在 cpp/build/<preset-name>/，
    如 cpp/build/gcc-debug/。依次查找：
      1. cpp/build/（无子目录的扁平构建）
      2. cpp/build/*/CMakeCache.txt（preset 构建）
    """
    # 1. 检查扁平构建目录
    flat_build = CPP_DIR / "build"
    if (flat_build / "CMakeCache.txt").exists():
        return flat_build

    # 2. 扫描 preset 子目录
    builds_root = CPP_DIR / "build"
    if builds_root.is_dir():
        for child in sorted(builds_root.iterdir()):
            if child.is_dir() and (child / "CMakeCache.txt").exists():
                return child

    return None


def run_gate(name: str, cmd: List[str], timeout: int = 120) -> Tuple[str, int, str]:
    """运行一个门禁检查。
    返回 (status, exit_code, output).
    """
    try:
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        output = result.stdout.strip()
        if result.returncode == 0:
            return "PASS", 0, output
        elif result.returncode == 2:
            return "SKIP", 0, output  # 工具未安装
        else:
            return "FAIL", result.returncode, output
    except subprocess.TimeoutExpired:
        return "FAIL", 1, f"超时 ({timeout}s)"
    except Exception as e:
        return "FAIL", 1, str(e)


def gate_format_check(json_mode: bool = False) -> Tuple[str, int, str]:
    """G1: clang-format 格式化检查。"""
    cmd = [sys.executable, str(SCRIPT_DIR / "run_format_check.py"), "--cpp-dir", str(CPP_DIR)]
    if json_mode:
        cmd.append("--json")
    return run_gate("G1-Format", cmd, timeout=30)


def gate_static_analysis(build_dir: Path, json_mode: bool = False) -> Tuple[str, int, str]:
    """G2: 静态分析。"""
    cmd = [sys.executable, str(SCRIPT_DIR / "run_static_analysis.py"), "--cpp-dir", str(CPP_DIR), "--build-dir", str(build_dir)]
    if json_mode:
        cmd.append("--json")
    return run_gate("G2-StaticAnalysis", cmd, timeout=180)


def gate_boundary_check(json_mode: bool = False) -> Tuple[str, int, str]:
    """G3: 架构边界检查。"""
    cmd = [sys.executable, str(SCRIPT_DIR / "run_boundary_check.py"), "--cpp-dir", str(CPP_DIR)]
    if json_mode:
        cmd.append("--json")
    return run_gate("G3-Boundary", cmd, timeout=30)


def gate_build(build_dir: Path) -> Tuple[str, int, str]:
    """G4: 编译检查（cmake --build with Werror）。"""
    if not (build_dir / "CMakeCache.txt").exists():
        return "FAIL", 1, f"构建目录未配置: {build_dir} — 请先运行 cmake 配置（如 cmake --preset gcc-debug）"

    try:
        result = subprocess.run(
            ["cmake", "--build", str(build_dir), "--target", "openocean_core"],
            capture_output=True, text=True, timeout=120
        )
        output = result.stdout.strip()
        # 只取最后 20 行（编译输出很长）
        lines = output.split("\n")
        short_output = "\n".join(lines[-20:]) if len(lines) > 20 else output

        if result.returncode == 0:
            return "PASS", 0, short_output
        else:
            # 提取错误行
            error_lines = [l for l in lines if "error:" in l or "Error:" in l]
            return "FAIL", result.returncode, "\n".join(error_lines[:30])
    except subprocess.TimeoutExpired:
        return "FAIL", 1, "编译超时 (120s)"
    except Exception as e:
        return "FAIL", 1, str(e)


def gate_tests(build_dir: Path, include_stress: bool = False) -> Tuple[str, int, str]:
    """G5: 单元测试。"""
    if not (build_dir / "CTestTestfile.cmake").exists():
        return "FAIL", 1, f"测试未配置: {build_dir} — 请先运行 cmake 配置"

    ctest_cmd = ["ctest", "--test-dir", str(build_dir), "--output-on-failure"]

    if not include_stress:
        # 按 CTest 标签排除 stress（-LE = label exclude，而非 -E name exclude）
        ctest_cmd.extend(["-LE", "stress"])

    try:
        result = subprocess.run(ctest_cmd, capture_output=True, text=True, timeout=120)
        output = result.stdout.strip()

        if result.returncode == 0:
            # 返回字符串（不是 list），避免后续 output.split() 崩溃
            lines = output.split("\n") if output else [""]
            return "PASS", 0, "\n".join(lines[-5:])  # 最后 5 行摘要
        else:
            # 提取失败测试
            fail_lines = [l for l in output.split("\n") if "FAILED" in l or "***Failed" in l]
            return "FAIL", result.returncode, "\n".join(fail_lines[:20])
    except subprocess.TimeoutExpired:
        return "FAIL", 1, "测试超时 (120s)"
    except Exception as e:
        return "FAIL", 1, str(e)


def gate_sanitizer(sanitizer: str) -> Tuple[str, int, str]:
    """G6: Sanitizer 检查（ASan / UBSan）。"""
    build_dir_name = f"gcc-{sanitizer.lower()}"
    build_dir = CPP_DIR / "build" / build_dir_name

    if not (build_dir / "CMakeCache.txt").exists():
        return "FAIL", 1, f"{build_dir} 未配置 — 请先运行: cmake --preset gcc-{sanitizer.lower()}"

    try:
        build_result = subprocess.run(
            ["cmake", "--build", str(build_dir)],
            capture_output=True, text=True, timeout=180
        )
        if build_result.returncode != 0:
            error_lines = [l for l in build_result.stderr.split("\n") if "error:" in l]
            return "FAIL", build_result.returncode, "\n".join(error_lines[:20])

        test_result = subprocess.run(
            ["ctest", "--test-dir", str(build_dir), "--output-on-failure", "-E", "(stress)"],
            capture_output=True, text=True, timeout=180
        )

        if test_result.returncode == 0:
            return "PASS", 0, f"{sanitizer} 检查通过"
        else:
            fail_lines = [l for l in test_result.stdout.split("\n") if "FAILED" in l or sanitizer in l]
            return "FAIL", test_result.returncode, "\n".join(fail_lines[:20])
    except subprocess.TimeoutExpired:
        return "FAIL", 1, f"{sanitizer} 检查超时"
    except Exception as e:
        return "FAIL", 1, str(e)


def run_level(level: str, json_mode: bool = False,
              build_dir_override: Optional[Path] = None) -> Dict[str, Any]:
    """运行指定层级的全部门禁。"""
    # 自动发现构建目录
    build_dir = build_dir_override or find_build_dir()
    if build_dir is None:
        build_dir = CPP_DIR / "build"  # fallback for error messages

    results: Dict[str, Any] = {
        "meta": {
            "level": level,
            "timestamp": datetime.now(timezone.utc).isoformat(),
            "project": "OpenOcean",
            "cpp_dir": str(CPP_DIR),
            "build_dir": str(build_dir),
        },
        "gates": {},
        "summary": {"total": 0, "pass": 0, "fail": 0, "skip": 0},
    }

    gates: List[Tuple[str, str, Any]] = []

    # L0: 快速门禁
    if level in ("L0", "L1", "L2"):
        gates.append(("G4-Build", "编译检查", lambda bd=build_dir: gate_build(bd)))
        gates.append(("G3-Boundary", "架构边界", lambda: gate_boundary_check(json_mode)))
        gates.append(("G1-Format", "格式化检查", lambda: gate_format_check(json_mode)))

    # L1: 标准门禁
    if level in ("L1", "L2"):
        gates.append(("G5-Tests", "单元测试", lambda bd=build_dir: gate_tests(bd, include_stress=False)))

    # L2: 全量门禁
    if level == "L2":
        gates.append(("G2-StaticAnalysis", "静态分析", lambda bd=build_dir: gate_static_analysis(bd, json_mode)))
        gates.append(("G5-Tests-Stress", "压力测试", lambda bd=build_dir: gate_tests(bd, include_stress=True)))
        gates.append(("G6-ASan", "AddressSanitizer", lambda: gate_sanitizer("ASan")))
        gates.append(("G6-UBSan", "UndefinedBehaviorSanitizer", lambda: gate_sanitizer("UBSan")))

    # 执行
    any_fail = False
    for gate_id, gate_name, gate_fn in gates:
        print(f"\n{'='*60}")
        print(f"🏃 {gate_id}: {gate_name}")
        print(f"{'='*60}")

        status, code, output = gate_fn()
        results["gates"][gate_id] = {
            "name": gate_name,
            "status": status,
            "exit_code": code,
        }
        results["summary"]["total"] += 1

        if status == "PASS":
            results["summary"]["pass"] += 1
            icon = "✅"
        elif status == "SKIP":
            results["summary"]["skip"] += 1
            icon = "⚠️ "
        else:
            results["summary"]["fail"] += 1
            icon = "❌"
            any_fail = True

        print(f"  {icon} {status}")
        if output:
            # 截断过长的输出
            output_lines = output.split("\n")
            if len(output_lines) > 30:
                output = "\n".join(output_lines[:30]) + f"\n  ... ({len(output_lines) - 30} 行省略)"
            print(f"  {output}")

    return results


def print_summary(results: Dict[str, Any]):
    """打印汇总报告。"""
    s = results["summary"]
    total = s["total"]

    print(f"\n{'='*60}")
    print(f"📊 门禁检查汇总 — {results['meta']['level']}")
    print(f"{'='*60}")
    print(f"  总计: {total}  通过: {s['pass']}  失败: {s['fail']}  跳过: {s['skip']}")

    if s["fail"] == 0 and s["total"] == s["pass"] + s["skip"]:
        print(f"\n  🎉 全部门禁通过！")
    elif s["fail"] > 0:
        print(f"\n  🔴 {s['fail']} 个门禁未通过，请修复后重试。")
        for gate_id, gate_info in results["gates"].items():
            if gate_info["status"] == "FAIL":
                print(f"     ❌ {gate_id}: {gate_info['name']}")


def main():
    parser = argparse.ArgumentParser(
        description="OpenOcean 一键门禁检查总脚本",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
层级说明:
  L0  快速门禁 (pre-commit) — 格式化 + 边界 + 编译 (~30s)
  L1  标准门禁 (CI push)    — L0 + 单元测试 (~60s)
  L2  全量门禁 (CI PR)      — L1 + 静态分析 + 压力 + Sanitizer (~5min)

示例:
  python scripts/quality_gates/run_all_gates.py --level L0
  python scripts/quality_gates/run_all_gates.py --level L2 --json --output report.json
        """
    )
    parser.add_argument("--level", choices=["L0", "L1", "L2"], default="L1",
                        help="门禁层级 (默认: L1)")
    parser.add_argument("--json", action="store_true", help="输出 JSON 格式结果")
    parser.add_argument("--output", default=None, help="JSON 报告输出路径")
    args = parser.parse_args()

    start_time = time.time()
    results = run_level(args.level, json_mode=args.json)
    elapsed = time.time() - start_time

    results["meta"]["elapsed_seconds"] = round(elapsed, 1)
    print_summary(results)

    # JSON 输出
    if args.json or args.output:
        json_str = json.dumps(results, ensure_ascii=False, indent=2)
        if args.output:
            output_path = Path(args.output)
            output_path.parent.mkdir(parents=True, exist_ok=True)
            output_path.write_text(json_str, encoding="utf-8")
            print(f"\n📄 报告已写入: {output_path}")
        else:
            print(f"\n{json_str}")

    # 返回码
    if results["summary"]["fail"] > 0:
        sys.exit(1)
    sys.exit(0)


if __name__ == "__main__":
    main()
