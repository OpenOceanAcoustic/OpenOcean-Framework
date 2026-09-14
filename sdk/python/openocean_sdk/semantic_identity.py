"""SHA-256 identities over Framework's versioned canonical semantic byte encoding.

The byte grammar is shared with hashing/semantic_encoding.cpp. The digest
algorithm is explicit: this is not the native four-lane XXH64 cache digest.
JSON formatting, display strings and object insertion order never enter identity.
"""
from __future__ import annotations
import hashlib
import struct
from typing import Any
from .json_boundary import copy_json


def semantic_digest(domain: str, value: Any) -> str:
    if not isinstance(domain, str) or not domain:
        raise ValueError('Semantic identity domain must be a nonempty string')
    owned = copy_json(value)
    digest = hashlib.sha256()

    def number(value: int) -> None:
        digest.update(struct.pack('>Q', value))

    def text(value: str) -> None:
        encoded = value.encode('utf-8', errors='strict')
        number(len(encoded))
        digest.update(encoded)

    def feed(item: Any) -> None:
        if item is None:
            number(0)
        elif type(item) is bool:
            number(1)
            number(int(item))
        elif type(item) is int:
            number(2 if item >= 0 else 3)
            number(item & ((1 << 64) - 1))
        elif type(item) is float:
            number(4)
            digest.update(struct.pack('>d', 0.0 if item == 0 else item))
        elif type(item) is str:
            number(5)
            text(item)
        elif type(item) is list:
            number(6)
            number(len(item))
            for child in item:
                feed(child)
        else:
            number(7)
            number(len(item))
            for key in sorted(item, key=lambda value: value.encode('utf-8')):
                text(key)
                feed(item[key])

    text('openocean.semantic_value.v1')
    text(domain)
    feed(owned)
    return 'sha256:' + digest.hexdigest()
