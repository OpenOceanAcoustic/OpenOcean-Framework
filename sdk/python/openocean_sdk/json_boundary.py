"""Finite JSON boundary decoding and semantic-object copying (no text round trips)."""
from __future__ import annotations

import decimal
import json
import math
from typing import Any

MAX_BYTES = 16 * 1024 * 1024
MAX_DEPTH = 64
MAX_NODES = 1024 * 1024


def copy_json(value: Any, *, max_bytes: int = MAX_BYTES, max_depth: int = MAX_DEPTH,
              max_nodes: int = MAX_NODES) -> Any:
    """Return a detached JSON tree; reject cycles, non-string keys and lossy coercions."""
    if min(max_bytes, max_depth, max_nodes) <= 0:
        raise ValueError("JSON budgets must be positive")
    nodes = 0
    byte_count = 0
    ancestors: set[int] = set()

    def copy(item: Any, depth: int) -> Any:
        nonlocal nodes, byte_count
        nodes += 1
        if nodes > max_nodes:
            raise ValueError("JSON node budget exceeded")
        if type(item) in (list, dict):
            if depth >= max_depth or id(item) in ancestors:
                raise ValueError("JSON depth budget exceeded or cyclic object")
            ancestors.add(id(item))
            try:
                if isinstance(item, list):
                    return [copy(child, depth + 1) for child in item]
                result = {}
                for key, child in item.items():
                    if not isinstance(key, str):
                        raise ValueError("JSON object keys must be strings")
                    copy(key, depth + 1)  # Count keys and validate Unicode.
                    result[key] = copy(child, depth + 1)
                return result
            finally:
                ancestors.remove(id(item))
        if item is None or type(item) is bool:
            return item
        if type(item) is str:
            byte_count += len(item.encode("utf-8", errors="strict"))
            if byte_count > max_bytes:
                raise ValueError("JSON string budget exceeded")
            return item
        if type(item) is int:
            if not -(2**63) <= item <= 2**64 - 1:
                raise ValueError("JSON integer outside signed/unsigned 64-bit range")
            return item
        if type(item) is float and math.isfinite(item):
            return item
        raise ValueError("Unsupported or nonfinite JSON value")

    return copy(value, 0)


def parse_json(text: str | bytes, *, max_bytes: int = MAX_BYTES,
               max_depth: int = MAX_DEPTH, max_nodes: int = MAX_NODES) -> Any:
    if len(text) > max_bytes:
        raise ValueError("JSON byte budget exceeded")
    if isinstance(text, bytes):
        text = text.decode("utf-8", errors="strict")
    if len(text.encode("utf-8", errors="strict")) > max_bytes:
        raise ValueError("JSON byte budget exceeded")

    def unique(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f"Duplicate JSON member: {key}")
            result[key] = value
        return result

    def integer(token: str) -> int:
        value = int(token)
        if not -(2**63) <= value <= 2**64 - 1:
            raise ValueError("JSON integer outside signed/unsigned 64-bit range")
        return value

    def real(token: str) -> float:
        value = float(token)
        if not math.isfinite(value) or (value == 0 and decimal.Decimal(token) != 0):
            raise ValueError("JSON float outside representable range")
        return value

    def constant(token: str) -> None:
        raise ValueError(f"Nonfinite JSON constant: {token}")

    try:
        value = json.loads(text, object_pairs_hook=unique, parse_int=integer,
                           parse_float=real, parse_constant=constant)
        return copy_json(value, max_bytes=max_bytes, max_depth=max_depth, max_nodes=max_nodes)
    except RecursionError as exc:
        raise ValueError("JSON nesting exceeds decoder capacity") from exc
