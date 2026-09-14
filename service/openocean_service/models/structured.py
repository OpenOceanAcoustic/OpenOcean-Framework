"""Structured JSON ownership and explicit legacy-wire conversion boundaries."""
from __future__ import annotations

from copy import deepcopy
import json
import math
from typing import Any, ClassVar
from pydantic import BaseModel, ConfigDict, model_validator

MAX_JSON_BYTES = 16 * 1024 * 1024
MAX_JSON_DEPTH = 64


def parse_json(text: str) -> Any:
    if len(text.encode('utf-8')) > MAX_JSON_BYTES:
        raise ValueError('JSON exceeds byte budget')
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError('duplicate JSON object member')
            result[key] = value
        return result
    def invalid_constant(value):
        raise ValueError('nonfinite JSON value: ' + value)
    try:
        parsed = json.loads(text, object_pairs_hook=pairs, parse_constant=invalid_constant)
    except RecursionError as error:
        raise ValueError('JSON exceeds decoder nesting budget') from error
    return copy_json(parsed)


def copy_json(value: Any) -> Any:
    pending = [(value, 0)]
    count = 0
    while pending:
        item, depth = pending.pop()
        count += 1
        if depth > MAX_JSON_DEPTH or count > 1_000_000:
            raise ValueError('structured value exceeds depth/member budget')
        if isinstance(item, dict):
            if not all(isinstance(key, str) for key in item):
                raise ValueError('JSON object keys must be strings')
            pending.extend((child, depth + 1) for child in item.values())
        elif isinstance(item, list):
            pending.extend((child, depth + 1) for child in item)
        elif item is not None and not isinstance(item, (str, bool, int, float)):
            raise ValueError('value is not JSON data')
        elif isinstance(item, float) and not math.isfinite(item):
            raise ValueError('JSON numbers must be finite')
    return deepcopy(value)


def object_copy(value: Any) -> dict[str, Any]:
    if not isinstance(value, dict):
        raise ValueError('structured document must be an object')
    return copy_json(value)


def legacy_object(value: Any) -> dict[str, Any]:
    """Only compatibility DTOs and versioned storage migration may parse strings."""
    return object_copy(parse_json(value) if isinstance(value, str) else value)


class StructuredRequest(BaseModel):
    model_config = ConfigDict(extra='forbid')
    legacy_fields: ClassVar[dict[str, str]] = {}
    legacy_paths: ClassVar[dict[str, str]] = {}

    @model_validator(mode='before')
    @classmethod
    def convert_legacy(cls, value):
        if not isinstance(value, dict):
            return value
        data = dict(value)
        for legacy, current in cls.legacy_fields.items():
            if legacy not in data:
                continue
            if current in data:
                raise ValueError(f'dual representations {current} and {legacy} are forbidden')
            data[current] = legacy_object(data.pop(legacy))
        for legacy, current in cls.legacy_paths.items():
            if legacy not in data:
                continue
            if current in data:
                raise ValueError(f'dual representations {current} and {legacy} are forbidden')
            path = data.pop(legacy)
            if not isinstance(path, str):
                raise ValueError('legacy field path must be a string')
            segments = [] if not path else path.split('.')
            if any(not segment for segment in segments):
                raise ValueError('legacy field path contains empty segment')
            data[current] = segments
        return data


def validate_path(path: list[str | int]) -> list[str | int]:
    if not isinstance(path, list) or len(path) > 64:
        raise ValueError('field path exceeds depth budget')
    for segment in path:
        if isinstance(segment, bool) or not isinstance(segment, (str, int)):
            raise ValueError('field segment must be key or index')
        if isinstance(segment, str) and (not segment or '\0' in segment or len(segment.encode()) > 4096):
            raise ValueError('invalid field key')
        if isinstance(segment, int) and (segment < 0 or segment > 9007199254740991):
            raise ValueError('invalid field index')
    return list(path)
