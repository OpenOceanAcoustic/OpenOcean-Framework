from __future__ import annotations
import json
from pathlib import Path
from typing import Any
from openocean_service.models.structured import parse_json, object_copy


def _read_json_file(path: Path, label: str, max_bytes: int = 512 * 1024) -> dict[str, Any]:
    if not path.is_file():
        raise FileNotFoundError(f"{label} not found: {path}")
    with path.open("rb") as stream:
        raw = stream.read(max_bytes + 1)
    if len(raw) > max_bytes:
        raise ValueError(f"{label} is too large")
    parsed = parse_json(raw.decode("utf-8"))
    if not isinstance(parsed, dict):
        raise ValueError(f"{label} must be a JSON object")
    return parsed


def _read_text_file(path: Path, label: str, max_bytes: int = 512 * 1024) -> str:
    if not path.is_file():
        raise FileNotFoundError(f"{label} not found: {path}")
    with path.open("rb") as stream:
        raw = stream.read(max_bytes + 1)
    if len(raw) > max_bytes:
        raise ValueError(f"{label} is too large")
    return raw.decode("utf-8")


def _resolve_package_relative(install_root: Path, relative_path: str, label: str) -> Path:
    if not relative_path:
        raise ValueError(f"{label} path is empty")
    path = (install_root / relative_path).resolve()
    try:
        path.relative_to(install_root)
    except ValueError as exc:
        raise ValueError(f"{label} path escapes plugin install root") from exc
    return path


