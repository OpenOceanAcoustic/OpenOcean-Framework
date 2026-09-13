from __future__ import annotations
import json
from pathlib import Path
from typing import Any


def _json_text(value: dict | str) -> str:
    if isinstance(value, str):
        json.loads(value)
        return value
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def _json_value(text: str) -> dict | str:
    parsed = json.loads(text)
    return parsed if isinstance(parsed, dict) else text


def _read_json_file(path: Path, label: str, max_bytes: int = 512 * 1024) -> dict[str, Any]:
    if not path.is_file():
        raise FileNotFoundError(f"{label} not found: {path}")
    if path.stat().st_size > max_bytes:
        raise ValueError(f"{label} is too large")
    parsed = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(parsed, dict):
        raise ValueError(f"{label} must be a JSON object")
    return parsed


def _read_text_file(path: Path, label: str, max_bytes: int = 512 * 1024) -> str:
    if not path.is_file():
        raise FileNotFoundError(f"{label} not found: {path}")
    if path.stat().st_size > max_bytes:
        raise ValueError(f"{label} is too large")
    return path.read_text(encoding="utf-8")


def _resolve_package_relative(install_root: Path, relative_path: str, label: str) -> Path:
    if not relative_path:
        raise ValueError(f"{label} path is empty")
    path = (install_root / relative_path).resolve()
    try:
        path.relative_to(install_root)
    except ValueError as exc:
        raise ValueError(f"{label} path escapes plugin install root") from exc
    return path


