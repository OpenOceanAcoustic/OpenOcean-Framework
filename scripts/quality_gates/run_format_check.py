#!/usr/bin/env python3
"""
门禁 G1: 代码格式化检查（clang-format）

检查所有 C++ 源文件是否符合 .clang-format 规范。
生成格式化差异报告，返回违规文件列表。

用法:
    python scripts/quality_gates/run_format_check.py [--fix] [--cpp-dir <dir>]

返回码:
    0 — 全部通过
    1 — 存在格式化违规
    2 — clang-format 未安装
"""

import argparse
import subprocess
import sys
from pathlib import Path
from typing import List, Tuple

# Windows GBK 编码兼容：强制 stdout 使用 UTF-8
if hasattr(sys.stdout, 'reconfigure'):
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass


# 需要检查的文件扩展名
CPP_EXTENSIONS = {".hpp", ".h", ".cpp", ".cc", ".cxx", ".hxx"}


def find_cpp_files(root: Path) -> List[Path]:
    """递归查找所有 C++ 源文件，排除 third-party 和 build 目录。"""
    files = []
    for ext in CPP_EXTENSIONS:
        for f in root.rglob(f"*{ext}"):
            rel = str(f.relative_to(root)).replace("\\", "/")
            # 排除第三方和构建目录（统一正斜杠比较，兼容 Windows 反斜杠）
            if any(rel.startswith(p) for p in ("third-party/", "build/", "build-", ".git/")):
                continue
            files.append(f)
    return sorted(set(files))


def check_format(filepath: Path, clang_format: str) -> Tuple[bool, str]:
    """检查单个文件是否符合 clang-format。
    返回 (is_formatted, diff_output)。
    """
    try:
        result = subprocess.run(
            [clang_format, "-style=file", "--dry-run", "--Werror", str(filepath)],
            capture_output=True, text=True, timeout=10
        )
        if result.returncode != 0:
            # 获取格式化后的差异
            diff = subprocess.run(
                [clang_format, "-style=file", str(filepath)],
                capture_output=True, text=True, timeout=10
            )
            return False, diff.stdout
        return True, ""
    except subprocess.TimeoutExpired:
        return False, f"TIMEOUT: {filepath}"
    except Exception as e:
        return False, f"ERROR: {e}"


def apply_format(filepath: Path, clang_format: str) -> bool:
    """就地格式化文件。"""
    try:
        subprocess.run(
            [clang_format, "-style=file", "-i", str(filepath)],
            capture_output=True, text=True, timeout=10, check=True
        )
        return True
    except Exception as e:
        print(f"  格式化失败: {filepath} — {e}")
        return False


def find_clang_format() -> str:
    """查找 clang-format 可执行文件。"""
    # 常见路径
    candidates = [
        "clang-format",
        "clang-format.exe",
        "clang-format-18",
        "clang-format-17",
        "clang-format-16",
        "clang-format-15",
    ]
    for c in candidates:
        try:
            subprocess.run([c, "--version"], capture_output=True, check=True)
            return c
        except (FileNotFoundError, subprocess.CalledProcessError):
            continue
    return ""


def main():
    parser = argparse.ArgumentParser(description="门禁 G1: clang-format 格式化检查")
    parser.add_argument("--fix", action="store_true", help="自动修复格式化问题")
    parser.add_argument("--cpp-dir", default=None, help="C++ 项目根目录")
    parser.add_argument("--json", action="store_true", help="输出 JSON 格式结果")
    args = parser.parse_args()

    cpp_dir = Path(args.cpp_dir) if args.cpp_dir else Path(__file__).parent.parent.parent / "cpp"
    clang_format = find_clang_format()

    if not clang_format:
        msg = "clang-format 未安装 — 跳过格式化检查"
        if args.json:
            import json
            print(json.dumps({"status": "skipped", "reason": msg}))
        else:
            print(f"⚠️  {msg}")
        sys.exit(2)

    print(f"🔍 门禁 G1: 代码格式化检查 (clang-format)")
    print(f"   目录: {cpp_dir}")
    print(f"   工具: {clang_format}\n")

    files = find_cpp_files(cpp_dir)
    print(f"   扫描到 {len(files)} 个 C++ 文件\n")

    violations = []
    for f in files:
        ok, _ = check_format(f, clang_format)
        if not ok:
            rel = f.relative_to(cpp_dir)
            violations.append(f)
            print(f"  ❌ {rel}")

    if violations:
        print(f"\n  {len(violations)} 个文件存在格式化违规。")

        if args.fix:
            print(f"\n  正在自动修复...")
            fixed = 0
            for f in violations:
                if apply_format(f, clang_format):
                    fixed += 1
            print(f"  ✅ 已修复 {fixed}/{len(violations)} 个文件")
        else:
            print(f"  提示: 使用 --fix 自动修复，或运行:")
            print(f"    clang-format -style=file -i <file>")

        if args.json:
            import json
            print(json.dumps({
                "status": "failed",
                "violations": len(violations),
                "files": [str(f.relative_to(cpp_dir)) for f in violations]
            }))
        sys.exit(1)
    else:
        print(f"  ✅ 全部通过 ({len(files)} 个文件格式正确)")

        if args.json:
            import json
            print(json.dumps({"status": "passed", "files_checked": len(files)}))
        sys.exit(0)


if __name__ == "__main__":
    main()
