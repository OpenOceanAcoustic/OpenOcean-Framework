"""Build-time contract closure validation, shared by generation and binding."""
from __future__ import annotations

import hashlib
import json
import keyword
import re
from pathlib import Path
from typing import Any

from .model import ContractError
from .json_boundary import parse_json

PRIMITIVES = {"string", "bool", "int64", "float64", "artifact"}
CPP_WORDS = set("alignas alignof and and_eq asm atomic_cancel atomic_commit atomic_noexcept auto bitand bitor bool break case catch char char8_t char16_t char32_t class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield decltype default delete do double dynamic_cast else enum explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected public reflexpr register reinterpret_cast requires return short signed sizeof static static_assert static_cast struct switch synchronized template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq import module".split())


def identifier(value: Any) -> bool:
    return (isinstance(value, str) and re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", value) is not None
            and not keyword.iskeyword(value) and value not in CPP_WORDS)


def package_module(package_id: str) -> str:
    if not re.fullmatch(r"[a-z][a-z0-9]*(?:-[a-z0-9]+)*", package_id):
        raise ContractError("package.id", "expected a lowercase hyphenated package id")
    return package_id.replace("-", "_")


def referenced_ids(contract: dict[str, Any]) -> set[str]:
    result: set[str] = set()
    for field in contract["fields"]:
        if field["type"] == "ref":
            result.add(field["ref"])
        if field["type"] == "array" and field["items"] not in PRIMITIVES:
            result.add(field["items"])
    return result


def load_closure(paths: list[Path]) -> tuple[list[dict[str, Any]], dict[str, dict[str, Any]]]:
    packages: dict[str, dict[str, Any]] = {}
    contracts: dict[str, dict[str, Any]] = {}
    names: set[tuple[str, str]] = set()
    for path in paths:
        with path.open("rb") as stream:
            raw = stream.read(16 * 1024 * 1024 + 1)
        if len(raw) > 16 * 1024 * 1024:
            raise ContractError(str(path), "descriptor exceeds 16 MiB")
        try:
            descriptor = parse_json(raw)
        except (ValueError, UnicodeError) as exc:
            raise ContractError(str(path), str(exc)) from exc
        if not isinstance(descriptor, dict):
            raise ContractError(str(path), "expected descriptor object")
        if descriptor.get("format") != "openocean.contract-package.v1":
            raise ContractError(str(path), "unsupported descriptor format")
        identity = descriptor["package"]
        package_id = identity["id"]
        package_module(package_id)
        if package_id in packages:
            raise ContractError(package_id, "a generation unit must select one exact package version")
        if not isinstance(identity.get("version"), str) or not identity["version"]:
            raise ContractError(package_id, "package version is required")
        package = dict(descriptor, _raw=raw, _digest="sha256:" + hashlib.sha256(raw).hexdigest())
        packages[package_id] = package
        for contract in descriptor["contracts"]:
            cid = contract["id"]
            if not isinstance(cid, str) or not cid or cid in contracts:
                raise ContractError(str(cid), "duplicate or empty contract id")
            if not isinstance(contract.get("version"), str) or not contract["version"]:
                raise ContractError(cid, "contract version must be a nonempty string")
            name, namespace = contract["name"], contract["namespace"]
            if not identifier(name) or not all(identifier(part) for part in namespace.split("::")):
                raise ContractError(cid, "invalid portable type name or namespace")
            if (namespace, name) in names:
                raise ContractError(cid, "duplicate generated type name")
            names.add((namespace, name))
            field_names: set[str] = set()
            for field in contract["fields"]:
                fid = field["id"]
                if not identifier(fid) or fid in field_names or fid in {"validate", "to_dict", "from_dict", "to_json", "from_json"}:
                    raise ContractError(cid, f"invalid or duplicate field {fid}")
                field_names.add(fid)
                kind = field["type"]
                if kind not in PRIMITIVES | {"ref", "array"}:
                    raise ContractError(cid + "." + fid, "unsupported field type")
                if kind == "ref" and not isinstance(field.get("ref"), str):
                    raise ContractError(cid, "ref field requires contract id")
                if kind == "array" and not isinstance(field.get("items"), str):
                    raise ContractError(cid, "array requires a scalar or contract item type")
                if "shape" in field and (len(field["shape"]) > 1 or any(type(n) is not int or n < -1 for n in field["shape"])):
                    raise ContractError(cid, "wire arrays have one flat axis; use a typed grid for multidimensional shape")
            contracts[cid] = dict(contract, _package_id=package_id)
    if len(packages) > 256:
        raise ContractError("dependencies", "package budget exceeded")
    ordered: list[dict[str, Any]] = []
    visited: set[str] = set()
    def visit(package_id: str, ancestors: list[str]) -> None:
        chain = ancestors + [package_id]
        if package_id in ancestors or len(chain) > 16:
            raise ContractError("dependencies", "cycle/depth exceeded: " + " -> ".join(chain))
        if package_id in visited:
            return
        if package_id not in packages:
            raise ContractError("dependencies", "missing package: " + " -> ".join(chain))
        package = packages[package_id]
        for dependency in package.get("dependencies", []):
            dep_id = dependency["package_id"]
            visit(dep_id, chain)
            resolved = packages[dep_id]
            if (dependency["version"] != resolved["package"]["version"] or
                    dependency["digest"] != resolved["_digest"]):
                raise ContractError(dep_id, "dependency version or descriptor digest mismatch")
        visited.add(package_id)
        ordered.append(package)
    for package_id in sorted(packages):
        visit(package_id, [])
    # References must be reachable through declared dependencies, not just present.
    closures: dict[str, set[str]] = {}
    for package in ordered:
        pid = package["package"]["id"]
        closures[pid] = {pid}
        for dep in package.get("dependencies", []):
            closures[pid].update(closures[dep["package_id"]])
        for contract in package["contracts"]:
            for ref in referenced_ids(contract):
                if ref not in contracts or contracts[ref]["_package_id"] not in closures[pid]:
                    raise ContractError(contract["id"], f"undeclared or unresolved contract {ref}")
    return ordered, contracts


def ordered_contracts(package: dict[str, Any], contracts: dict[str, dict[str, Any]]) -> list[dict[str, Any]]:
    ordered: list[dict[str, Any]] = []
    visited: set[str] = set()
    own = {c["id"] for c in package["contracts"]}
    def visit(cid: str, ancestors: set[str]) -> None:
        if cid in ancestors:
            raise ContractError(cid, "recursive value type; use a separate reference contract")
        if cid in visited or cid not in own:
            return
        for ref in sorted(referenced_ids(contracts[cid])):
            visit(ref, ancestors | {cid})
        visited.add(cid)
        ordered.append(contracts[cid])
    for cid in sorted(own):
        visit(cid, set())
    return ordered
