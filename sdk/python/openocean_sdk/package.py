"""Emit the existing C++ builder's package spec from Python typed interfaces.

This does not install packages or launch workers. The C++ builder validates and
archives the resulting spec through the same path as native plugin authors.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path, PurePosixPath
from typing import Any, Mapping

from .binding import Node
from .descriptors import load_closure
from .model import ContractError
from .json_boundary import copy_json


def editor_payload(contract: dict[str, Any], closure: list[str]) -> dict[str, Any]:
    fields = []
    for index, spec in enumerate(contract["fields"]):
        kind = spec["type"]
        wire_type = ("array<float64>" if kind == "array" and spec["items"] == "float64" else
                     "json" if kind in {"array", "ref"} else "artifact_ref" if kind == "artifact" else kind)
        field = {"id": spec["id"], "display_name": spec.get("display_name", spec["id"]),
                 "type": wire_type, "required": spec.get("required", True) and "default" not in spec,
                 "display_order": index, "description": spec.get("description", ""),
                 "unit": spec.get("unit", ""), "group": spec.get("group", ""),
                 "importance": "advanced" if spec.get("advanced") else "normal",
                 "visibility": "advanced" if spec.get("advanced") else "normal",
                 "connectable": True, "enum_values": spec.get("enum", []),
                 "shape": spec.get("shape", []), "semantic_tags": [spec["role"]] if "role" in spec else []}
        if "default" in spec:
            field["default_value_object"] = copy_json(spec["default"])
        for bound in ("min", "max"):
            if bound in spec:
                field[bound] = spec[bound]
        fields.append(field)
    return {"schema_id": contract["id"], "schema_version": contract["version"],
            "description": contract.get("description", ""), "fields": fields, "groups": [],
            "contract_package_closure": closure}


def python_package_spec(*, plugin_id: str, version: str, name: str, nodes: list[Node],
                        descriptors: list[Path], worker: Path,
                        runtime_files: Mapping[str, Path], roles: Mapping[str, str] | None = None,
                        timeout_ms: int = 30000, max_output_bytes: int = 16 * 1024 * 1024,
                        license_text: str = "") -> dict[str, Any]:
    packages, contracts = load_closure(descriptors)
    if not nodes or len({node.id for node in nodes}) != len(nodes):
        raise ContractError("plugin.nodes", "expected nonempty unique nodes")
    if not worker.is_file() or worker.suffix != ".py":
        raise ContractError("worker", "expected an existing Python entrypoint")
    if type(timeout_ms) is not int or not 0 < timeout_ms <= 86400000:
        raise ContractError("timeout_ms", "timeout must be positive and at most 24 hours")
    if type(max_output_bytes) is not int or not 0 < max_output_bytes <= 512 * 1024 * 1024:
        raise ContractError("max_output_bytes", "output budget must be finite and at most 512 MiB")
    by_id = {package["package"]["id"]: package for package in packages}
    closures: dict[str, set[str]] = {}
    for package in packages:
        pid = package["package"]["id"]
        closures[pid] = {pid}
        for dep in package.get("dependencies", []):
            closures[pid].update(closures[dep["package_id"]])
    payloads: dict[str, dict[str, Any]] = {}
    exported_nodes: list[dict[str, Any]] = []
    node_roles: list[dict[str, Any]] = []
    for node in nodes:
        for lock in node.dependency_lock():
            package = by_id.get(lock["package_id"])
            if package is None or package["_digest"] != lock["digest"] or package["package"]["version"] != lock["version"]:
                raise ContractError(node.id, "generated type differs from the supplied descriptor lock; regenerate")
        for contract in node.contracts():
            registered = contracts.get(contract["id"])
            if registered is None or {key: val for key, val in registered.items() if not key.startswith("_")} != contract:
                raise ContractError(node.id, "type definition differs from authoritative descriptor")
            needed = closures[registered["_package_id"]]
            closure = [package["_raw"].decode("utf-8") for package in packages if package["package"]["id"] in needed]
            payloads[contract["id"]] = editor_payload(contract, closure)
        descriptor = node.descriptor()
        for domain in ("input", "output", "parameter"):
            descriptor[domain + "_schemas"] = descriptor.pop(domain + "_schema_ids")
        descriptor.update(input_modes=["memory"], streaming_modes=["none"])
        exported_nodes.append(descriptor)
        role = (roles or {}).get(node.id, "algorithm")
        if role not in {"algorithm", "source", "sink", "visualization"}:
            raise ContractError(node.id, "this helper requires explicit adapter declarations for adapter nodes")
        node_roles.append({"node_id": node.id, "role": role, "activation_mode": "pure_data", "exec_outcomes": []})
    files = [{"source_path": str(worker.resolve()), "relative_path": "runtime/worker.py",
              "digest": "sha256:" + hashlib.sha256(worker.read_bytes()).hexdigest()}]
    for relative, source in sorted(runtime_files.items()):
        path = PurePosixPath(relative)
        if (path.is_absolute() or ".." in path.parts or "\\" in relative or
                len(path.parts) < 2 or path.parts[0] != "runtime" or relative == "runtime/worker.py"):
            raise ContractError(relative, "runtime file must have a unique safe runtime/ path")
        if not source.is_file() or source.is_symlink():
            raise ContractError(str(source), "runtime input must be a regular non-symlink file")
        files.append({"source_path": str(source.resolve()), "relative_path": relative,
                      "digest": "sha256:" + hashlib.sha256(source.read_bytes()).hexdigest()})
    return {"format": "openocean.plugin_package_spec.v3",
            "required_capabilities": ["domain_contracts.v1", "structured_values.v1"],
            "plugin": {"plugin_id": plugin_id, "name": name, "version": version, "abi_version": "m14",
                       "runtime_requirements": [], "payloads": [payloads[key] for key in sorted(payloads)],
                       "nodes": exported_nodes},
            "nodes": node_roles, "license": license_text,
            "execution": {"kind": "python_worker", "entrypoint": "runtime/worker.py",
                          "source_executable": str(worker.resolve()), "runtime_files": files,
                          "timeout_ms": timeout_ms, "max_stdout_bytes": max_output_bytes,
                          "max_stderr_bytes": 256 * 1024}}
