"""Validate monorepo product sources; external plugins retain exact Git pins."""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
INTERNAL_PATHS = {"framework": ".", "service": "service", "studio": "studio"}


def git(root: Path, *args: str) -> str:
    return subprocess.check_output(["git", "-C", str(root), *args], text=True).strip()


def validate(root: Path, lock: dict, plugin_root: Path | None = None,
             require_external: bool = False, resolve: bool = False) -> dict:
    root = root.resolve()
    if lock.get("format") != "openocean.distribution.lock.v2":
        raise ValueError("expected openocean.distribution.lock.v2")
    if lock.get("repository") != "OpenOceanAcoustic/OpenOcean-Framework":
        raise ValueError("unexpected product repository")
    if lock.get("product_version") != (root / "distribution/VERSION").read_text().strip():
        raise ValueError("product VERSION mismatch")
    if lock.get("target") != "windows-x86_64":
        raise ValueError("portable release currently targets windows-x86_64")
    components = lock["components"]
    if set(components) != {*INTERNAL_PATHS, "bellhop_reference_plugin"}:
        raise ValueError("unexpected component set")
    for name, relative in INTERNAL_PATHS.items():
        item = components[name]
        if item.get("path") != relative:
            raise ValueError(f"component path mismatch: {name}")
        if item.get("component_version") != (root / relative / "VERSION").read_text().strip():
            raise ValueError(f"component VERSION mismatch: {name}")
    expected_contracts = {
        "framework": {"app_host": "openocean.app_host.control.v1", "stable_abi": "openocean.stable_payload.v1"},
        "service": {"rest": "openocean.service.rest.v1"},
        "studio": {"rest": "openocean.service.rest.v1", "runtime_config": "openocean.studio.runtime_config.v1"},
    }
    for name, contracts in expected_contracts.items():
        if components[name].get("contracts") != contracts:
            raise ValueError(f"contract mismatch: {name}")
    service_schema = (root / "service/contracts/openapi.json").read_bytes()
    studio_schema = (root / "studio/contracts/openapi.json").read_bytes()
    digest = hashlib.sha256(service_schema).hexdigest()
    if digest != components["service"].get("openapi_sha256"):
        raise ValueError("Service OpenAPI digest mismatch")
    if service_schema != studio_schema:
        raise ValueError("Studio OpenAPI is not synchronized with Service")
    studio_lock = json.loads((root / "studio/contracts/openapi.lock.json").read_text())
    if (studio_lock.get("format") != "openocean.studio.openapi_lock.v2"
            or studio_lock.get("service_schema") != "service/contracts/openapi.json"
            or studio_lock.get("rest_contract") != expected_contracts["service"]["rest"]
            or studio_lock.get("openapi_sha256") != digest):
        raise ValueError("Studio OpenAPI lock mismatch")
    external = components["bellhop_reference_plugin"]
    if external.get("repository") != "OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop":
        raise ValueError("unexpected external plugin repository")
    for key in ("commit", "source_tree"):
        if not re.fullmatch(r"[0-9a-f]{40}", external.get(key, "")):
            raise ValueError(f"external plugin {key} must be an exact Git identity")
    models = external.get("models")
    if not isinstance(models, list) or len(models) != 1:
        raise ValueError("reference plugin requires its exact RayMode model closure")
    model = models[0]
    if (model.get("path") != "model/openocean_bellhop" or
            model.get("repository") != "OpenOceanAcoustic/OpenOcean-Field-RayMode"):
        raise ValueError("unexpected reference model path or repository")
    for key in ("commit", "source_tree"):
        if not re.fullmatch(r"[0-9a-f]{40}", model.get(key, "")):
            raise ValueError(f"external model {key} must be an exact Git identity")
    if require_external and plugin_root is None:
        raise ValueError("release verification requires --plugin-root at the locked commit")
    if plugin_root is not None:
        plugin_root = plugin_root.resolve()
        if Path(git(plugin_root, "rev-parse", "--show-toplevel")).resolve() != plugin_root:
            raise ValueError("plugin must be an independent checkout")
        if (git(plugin_root, "rev-parse", "HEAD") != external["commit"]
                or git(plugin_root, "rev-parse", "HEAD^{tree}") != external["source_tree"]):
            raise ValueError("external plugin commit/tree mismatch")
        if git(plugin_root, "status", "--porcelain", "--untracked-files=normal"):
            raise ValueError("external plugin checkout must be clean")
        gitlinks = [line for line in git(plugin_root, "ls-tree", "-r", "HEAD").splitlines()
                    if line.startswith("160000 ")]
        if gitlinks != [f"160000 commit {model['commit']}\t{model['path']}"]:
            raise ValueError("external plugin gitlink closure differs from locked model")
        declared_url = git(plugin_root, "config", "-f", ".gitmodules",
                           "--get", "submodule.openocean_bellhop.url")
        if declared_url != f"https://github.com/{model['repository']}.git":
            raise ValueError("external model repository differs from plugin submodule declaration")
        model_root = (plugin_root / model["path"]).resolve()
        if not model_root.is_relative_to(plugin_root):
            raise ValueError("external model checkout escapes the plugin root")
        if Path(git(model_root, "rev-parse", "--show-toplevel")).resolve() != model_root:
            raise ValueError("external model submodule is not initialized")
        if (git(model_root, "rev-parse", "HEAD") != model["commit"] or
                git(model_root, "rev-parse", "HEAD^{tree}") != model["source_tree"]):
            raise ValueError("external model commit/tree mismatch")
        if git(model_root, "status", "--porcelain", "--untracked-files=normal"):
            raise ValueError("external model checkout must be clean")
    result = copy.deepcopy(lock)
    result.update(ok=True, component_count=4, external_verified=plugin_root is not None)
    if resolve:
        if not require_external:
            raise ValueError("--resolve requires --require-external")
        if Path(git(root, "rev-parse", "--show-toplevel")).resolve() != root:
            raise ValueError("product must be the monorepo checkout root")
        if git(root, "status", "--porcelain", "--untracked-files=normal"):
            raise ValueError("release source checkout must be clean")
        commit = git(root, "rev-parse", "HEAD")
        for name, relative in INTERNAL_PATHS.items():
            result["components"][name].update(
                repository=lock["repository"], commit=commit,
                source_tree=git(root, "rev-parse", "HEAD^{tree}" if relative == "." else f"HEAD:{relative}"),
            )
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lock", type=Path, default=ROOT / "distribution/openocean-distribution.lock.json")
    parser.add_argument("--plugin-root", type=Path)
    parser.add_argument("--require-external", action="store_true")
    parser.add_argument("--resolve", action="store_true")
    options = parser.parse_args()
    try:
        result = validate(ROOT, json.loads(options.lock.read_text()), options.plugin_root,
                          options.require_external, options.resolve)
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"distribution lock rejected: {error}\n")
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
