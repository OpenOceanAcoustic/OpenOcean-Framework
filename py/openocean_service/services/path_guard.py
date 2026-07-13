from __future__ import annotations

from pathlib import Path


class PathGuardError(ValueError):
    pass


def resolve_under(root: Path, value: str | Path) -> Path:
    root = root.resolve()
    path = Path(value)
    if not path.is_absolute():
        path = root / path
    path = path.resolve()
    try:
        path.relative_to(root)
    except ValueError as exc:
        raise PathGuardError(f"path escapes workspace: {path}") from exc
    return path


def validate_apkg_path(value: str | Path) -> Path:
    path = Path(value).resolve()
    if path.suffix != ".apkg":
        raise PathGuardError("plugin package must use .apkg extension")
    if not path.is_file() and not path.is_dir():
        raise PathGuardError(f"plugin package does not exist: {path}")
    return path
