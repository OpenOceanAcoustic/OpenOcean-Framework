from __future__ import annotations

from pathlib import Path

import pytest

from openocean_service.docs_facts import (
    lint_current_fact_paths,
    lint_current_fact_text,
)


def test_current_fact_lint_detects_mojibake_and_stale_phrases() -> None:
    issues = lint_current_fact_text(
        Path("sample.md"),
        "Good line\n"
        "坏行 鈥 锛\n"
        "乱码 褰撳墠\n"
        "The v1 service does not implement true running-time pause/cancel\n",
    )

    assert [(issue.kind, issue.marker) for issue in issues] == [
        ("mojibake", "鈥"),
        ("mojibake", "锛"),
        ("mojibake", "褰撳"),
        ("stale_phrase", "v1 service"),
        ("stale_phrase", "does not implement true running-time pause/cancel"),
    ]


def test_current_fact_lint_accepts_current_service_readme() -> None:
    repo_root = Path(__file__).resolve().parents[2]
    issues = lint_current_fact_paths([repo_root / "py" / "README.md"])

    assert issues == []


def test_current_fact_lint_accepts_authoritative_docs_repo_files() -> None:
    repo_root = Path(__file__).resolve().parents[2]
    docs_root = repo_root.parent / "OpenOcean-Framework-docs"
    if not docs_root.exists():
        pytest.skip("docs repository is not checked out next to the code repository")

    current = docs_root / "当前"
    files = [
        current / "README.md",
        current / "CODE_FACT_BASELINE.md",
        current / "FRAMEWORK_CANONICAL_DESIGN.md",
        current / "ACCEPTANCE_STANDARDS.md",
        current / "CURRENT_M00_M20_ROADMAP.md",
        current / "POST_M20_DEVELOPMENT_CHANGELOG.md",
        current / "SDK_AND_PLUGIN_INFRASTRUCTURE.md",
        current / "PROCESS_PLUGIN_RUNTIME.md",
    ]
    issues = lint_current_fact_paths(files)

    assert issues == []
