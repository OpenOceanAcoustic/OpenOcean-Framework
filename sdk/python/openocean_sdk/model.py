"""Strict wire conversion for generated dataclasses; no ambient type registry.

Contract identity belongs to the descriptor. References use generated explicit
class bindings, so installing a new package cannot replace an existing class.
"""
from __future__ import annotations

import dataclasses
import hashlib
import json
import math
from pathlib import Path
from typing import Any, ClassVar


class ContractError(ValueError):
    def __init__(self, path: str, message: str, code: str = "OO-CONTRACT-VALUE"):
        self.path, self.code = path, code
        super().__init__(f"{code}: {path}: {message}")


@dataclasses.dataclass(frozen=True, kw_only=True)
class Artifact:
    """Owned descriptor of an existing Framework Artifact, not arbitrary bytes."""

    descriptor: dict[str, Any]

    @classmethod
    def from_dict(cls, value: Any) -> Artifact:
        if not isinstance(value, dict):
            raise ContractError("artifact", "expected an Artifact descriptor")
        if value.get("kind") != "openocean.artifact_descriptor" or type(value.get("descriptor_version")) is not int or value["descriptor_version"] != 1:
            raise ContractError("artifact", "unsupported Artifact descriptor identity")
        transport = value.get("transport")
        if not isinstance(transport, dict) or transport.get("kind") not in {"file", "memory_map", "shared_memory", "external_uri"}:
            raise ContractError("artifact.transport", "unsupported Artifact transport")
        artifact = value.get("artifact")
        if not isinstance(artifact, dict):
            raise ContractError("artifact.artifact", "missing ArtifactRef")
        for key in ("artifact_id", "schema_id", "schema_version", "media_type", "artifact_uri", "digest"):
            if not isinstance(artifact.get(key), str) or not artifact[key] or "\0" in artifact[key]:
                raise ContractError(f"artifact.{key}", "expected a nonempty string")
        size = artifact.get("size_bytes")
        if type(size) is not int or not 0 <= size <= 2**64 - 1:
            raise ContractError("artifact.size_bytes", "expected an unsigned 64-bit size")
        # Deep-copy the validated JSON; callers cannot mutate their input into us.
        return cls(descriptor=json.loads(json.dumps(value, allow_nan=False)))

    def to_dict(self) -> dict[str, Any]:
        return json.loads(json.dumps(self.descriptor, allow_nan=False))

    def verify_file(self, path: Path) -> None:
        """Verify a file provided by the host; never resolve an arbitrary URI."""
        reference = self.descriptor["artifact"]
        digest = reference["digest"]
        if not digest.startswith("sha256:") or len(digest) != 71:
            raise ContractError("artifact.digest", "file verifier requires sha256:<hex>")
        hasher = hashlib.sha256()
        size = 0
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                size += len(chunk)
                if size > reference["size_bytes"]:
                    raise ContractError("artifact.size_bytes", "file exceeds declared size")
                hasher.update(chunk)
        if size != reference["size_bytes"] or hasher.hexdigest() != digest[7:]:
            raise ContractError("artifact", "file size or digest mismatch")


class ContractModel:
    __contract__: ClassVar[dict[str, Any]]
    __package__: ClassVar[dict[str, Any]]
    __package_closure__: ClassVar[list[dict[str, str]]] = []
    __references__: ClassVar[dict[str, type[ContractModel]]] = {}

    @classmethod
    def from_dict(cls, value: Any) -> ContractModel:
        if not isinstance(value, dict):
            raise ContractError(cls.__contract__["id"], "expected an object")
        specs = {field["id"]: field for field in cls.__contract__["fields"]}
        unknown = set(value) - set(specs)
        if unknown:
            raise ContractError(cls.__contract__["id"], f"unknown fields: {sorted(unknown)}")
        arguments: dict[str, Any] = {}
        for key, spec in specs.items():
            path = cls.__contract__["id"] + "." + key
            if key not in value:
                if "default" in spec:
                    arguments[key] = cls._decode(spec, spec["default"], path)
                elif not spec.get("required", True):
                    arguments[key] = None
                else:
                    raise ContractError(path, "required field is absent")
            else:
                arguments[key] = cls._decode(spec, value[key], path)
        result = cls(**arguments)
        result.validate()
        return result

    @classmethod
    def from_json(cls, value: str) -> ContractModel:
        def reject_constant(token: str) -> None:
            raise ContractError(cls.__contract__["id"], f"non-finite JSON value {token}")
        def unique_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
            result: dict[str, Any] = {}
            for key, item in pairs:
                if key in result:
                    raise ContractError(key, "duplicate JSON field")
                result[key] = item
            return result
        try:
            return cls.from_dict(json.loads(value, parse_constant=reject_constant,
                                            object_pairs_hook=unique_object))
        except json.JSONDecodeError as exc:
            raise ContractError(cls.__contract__["id"], str(exc)) from exc

    @classmethod
    def _decode(cls, spec: dict[str, Any], value: Any, path: str) -> Any:
        if value is None:
            if not spec.get("required", True):
                return None
            raise ContractError(path, "required field is null")
        kind = spec["type"]
        if kind == "ref":
            try:
                target = cls.__references__[spec["ref"]]
            except KeyError as exc:
                raise ContractError(path, "unresolved exact contract reference") from exc
            if type(value) is target:
                value.validate()
                return value
            return target.from_dict(value)
        if kind == "artifact":
            return Artifact.from_dict(value.to_dict() if isinstance(value, Artifact) else value)
        if kind == "array":
            if not isinstance(value, list):
                raise ContractError(path, "expected an array")
            item = spec["items"]
            item_spec = ({"type": item} if item in {"string", "bool", "int64", "float64", "artifact"}
                         else {"type": "ref", "ref": item})
            result = [cls._decode(item_spec, element, f"{path}[{index}]")
                      for index, element in enumerate(value)]
            shape = spec.get("shape", [])
            if shape and len(shape) == 1 and shape[0] >= 0 and len(result) != shape[0]:
                raise ContractError(path, f"expected {shape[0]} elements")
            if len(result) < spec.get("min_items", 0):
                raise ContractError(path, "array is too short")
            if len(result) > spec.get("max_items", 2**63 - 1):
                raise ContractError(path, "array is too long")
            return result
        finite = False
        if kind == "float64" and type(value) in (int, float):
            try:
                finite = math.isfinite(value)
            except OverflowError:
                finite = False
        valid = ((kind == "string" and isinstance(value, str)) or
                 (kind == "bool" and type(value) is bool) or
                 (kind == "int64" and type(value) is int and -(2**63) <= value < 2**63) or
                 (kind == "float64" and finite))
        if not valid:
            raise ContractError(path, f"expected {kind}")
        if "enum" in spec and value not in spec["enum"]:
            raise ContractError(path, "value is outside the declared enumeration")
        if "min" in spec and value < spec["min"]:
            raise ContractError(path, "value is below the declared minimum")
        if "max" in spec and value > spec["max"]:
            raise ContractError(path, "value exceeds the declared maximum")
        return float(value) if kind == "float64" else value

    def validate(self) -> None:
        for spec in self.__contract__["fields"]:
            self._decode(spec, getattr(self, spec["id"]), self.__contract__["id"] + "." + spec["id"])

    def to_dict(self) -> dict[str, Any]:
        self.validate()
        def encode(value: Any) -> Any:
            if isinstance(value, (ContractModel, Artifact)):
                return value.to_dict()
            if isinstance(value, list):
                return [encode(item) for item in value]
            return value
        return {field.name: encode(getattr(self, field.name)) for field in dataclasses.fields(self)}

    def to_json(self) -> str:
        return json.dumps(self.to_dict(), ensure_ascii=False, separators=(",", ":"), allow_nan=False)
