from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Iterable


MOJIBAKE_MARKERS: tuple[str, ...] = (
    "鈥",
    "锛",
    "鏃",
    "鍚",
    "浠ｇ",
    "鐨",
    "銆",
    "褰撳",
    "鏂囨",
    "鍘嗗",
    "棰勫",
    "€?",
    "\ufffd",
)

STALE_PHRASES: tuple[str, ...] = (
    "scenario-only",
    "v1 service",
    "does not implement true running-time pause/cancel",
    "Core 已统一水声物理 payload",
    "Core unified acoustic physical payload",
    "SDK is M21",
    "ProcessPool is M21",
    "Bellhop wrapper is the M14 mainline",
)


@dataclass(frozen=True)
class CurrentFactIssue:
    path: Path
    line: int
    kind: str
    marker: str
    text: str


def lint_current_fact_text(path: Path, text: str) -> list[CurrentFactIssue]:
    issues: list[CurrentFactIssue] = []
    for line_number, line in enumerate(text.splitlines(), start=1):
        for marker in MOJIBAKE_MARKERS:
            if marker in line:
                issues.append(
                    CurrentFactIssue(path, line_number, "mojibake", marker, line.strip())
                )
        for phrase in STALE_PHRASES:
            if phrase in line:
                issues.append(
                    CurrentFactIssue(path, line_number, "stale_phrase", phrase, line.strip())
                )
    return issues


def iter_text_files(root: Path, suffixes: Iterable[str] = (".md", ".html")) -> list[Path]:
    suffix_set = {suffix.lower() for suffix in suffixes}
    if root.is_file():
        return [root]
    return sorted(
        path
        for path in root.rglob("*")
        if path.is_file() and path.suffix.lower() in suffix_set
    )


def lint_current_fact_paths(paths: Iterable[Path]) -> list[CurrentFactIssue]:
    issues: list[CurrentFactIssue] = []
    for path in paths:
        text = path.read_text(encoding="utf-8")
        issues.extend(lint_current_fact_text(path, text))
    return issues
