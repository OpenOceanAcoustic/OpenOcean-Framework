"""Structured JSON ownership and explicit legacy-wire conversion boundaries."""
from __future__ import annotations

import json
import decimal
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
    def integer(token):
        value = int(token)
        if not -(2**63) <= value <= 2**64 - 1:
            raise ValueError('JSON integer outside signed/unsigned 64-bit range')
        return value
    def real(token):
        value = float(token)
        try:
            underflow = value == 0 and decimal.Decimal(token) != 0
        except decimal.InvalidOperation as error:
            raise ValueError('JSON float outside representable range') from error
        if not math.isfinite(value) or underflow:
            raise ValueError('JSON float outside representable range')
        return value
    try:
        parsed = json.loads(text, object_pairs_hook=pairs, parse_constant=invalid_constant,
                            parse_int=integer, parse_float=real)
    except RecursionError as error:
        raise ValueError('JSON exceeds decoder nesting budget') from error
    return copy_json(parsed)


def copy_json(value: Any) -> Any:
    """Copy an owned JSON tree, rejecting cycles, numeric loss and invalid Unicode."""
    count = 0
    byte_count = 0
    ancestors: set[int] = set()

    def charge(size):
        nonlocal byte_count
        byte_count += size
        if byte_count > MAX_JSON_BYTES:
            raise ValueError('structured JSON exceeds UTF-8 byte budget')

    def copy(item, depth):
        nonlocal count
        count += 1
        if depth > MAX_JSON_DEPTH or count > 1_000_000:
            raise ValueError('structured value exceeds depth/member budget')
        if type(item) in (dict, list):
            if id(item) in ancestors:
                raise ValueError('cyclic JSON object')
            ancestors.add(id(item))
            charge(2 + max(0, len(item) - 1))
            try:
                if type(item) is list:
                    return [copy(child, depth + 1) for child in item]
                result = {}
                for key, child in item.items():
                    if type(key) is not str:
                        raise ValueError('JSON object keys must be strings')
                    copy(key, depth + 1)
                    charge(1)
                    result[key] = copy(child, depth + 1)
                return result
            finally:
                ancestors.remove(id(item))
        if type(item) is str:
            # Conservative encoded size includes quoting and control escapes.
            charge(2 + len(item.encode('utf-8', errors='strict')) +
                   sum(5 if ord(ch) < 32 else 1 if ch in ('"', '\\') else 0 for ch in item))
            return item
        if item is None or type(item) is bool:
            charge(5 if item is False else 4)
            return item
        if type(item) is int:
            if not -(2**63) <= item <= 2**64 - 1:
                raise ValueError('JSON integer outside signed/unsigned 64-bit range')
            charge(len(str(item)))
            return item
        if type(item) is float and math.isfinite(item):
            charge(len(repr(item)))
            return item
        raise ValueError('unsupported or nonfinite JSON value')

    return copy(value, 0)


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
