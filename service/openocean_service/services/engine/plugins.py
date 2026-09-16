from __future__ import annotations

import json
import logging
import shutil
import uuid
from pathlib import Path
from typing import Any

from openocean_service.adapters.app_host import AppHostError
from openocean_service.adapters.process import ProcessExecutionError, run_process
from openocean_service.services.path_guard import validate_apkg_path

from .documents import _read_json_file, _read_text_file, _resolve_package_relative


class PluginsService:
    def __init__(self, *, adapter, config, host_documents):
        self.adapter = adapter
        self.config = config
        self.host_documents = host_documents

    def catalog(self, *, refresh: bool = False) -> dict:
        value = self.host_documents._host_command({"command": "plugin_catalog", "refresh": refresh})
        return {"ok": True, **value}

    def list_plugins(self) -> dict:
        result = self.adapter.probe()
        return {
            "ok": bool(result.get("ok", False)),
            "packages": result.get("packages", []),
            "package_count": int(result.get("package_count", 0)),
        }


    def install_plugin(self, apkg_path: str, mode: str = "reject") -> dict:
        apkg = validate_apkg_path(apkg_path)
        command = self.host_documents._host_command(
            {"command": "install_plugin", "apkg": str(apkg), "mode": mode}
        )
        return {
            "ok": True,
            "plugin_id": command.get("plugin_id", ""),
            "plugin_version": command.get("plugin_version", ""),
            "abi_version": command.get("abi_version", ""),
            "install_root": command.get("install_root", ""),
            "generation": command.get("generation", 0),
        }


    def uninstall_plugin(self, plugin_id: str, plugin_version: str) -> dict:
        command = self.host_documents._host_command(
            {
                "command": "uninstall_plugin",
                "plugin_id": plugin_id,
                "plugin_version": plugin_version,
            }
        )
        return {
            "ok": True,
            "plugin_id": command.get("plugin_id", ""),
            "plugin_version": command.get("plugin_version", ""),
            "former_install_root": command.get("former_install_root", ""),
            "generation": int(command.get("generation", 0)),
        }


    def install_uploaded_apkg(self, uploaded_root: Path) -> dict:
        apkg = validate_apkg_path(uploaded_root)
        self.config.uploads_root.mkdir(parents=True, exist_ok=True)
        staged = self.config.uploads_root / f"staged-{uuid.uuid4().hex}.apkg"
        result, failure = None, None
        try:
            if apkg.is_file():
                shutil.copy2(apkg, staged)
            else:
                shutil.copytree(apkg, staged)
            result = self.install_plugin(str(staged))
        except BaseException as exc:
            failure = exc
            raise
        finally:
            issue = self.cleanup_upload_root(staged)
            if issue:
                if failure is not None:
                    failure.add_note(f"Upload cleanup requires reconciliation: {issue}")
                elif result is not None:
                    result.setdefault("cleanup_warnings", []).append(issue)
        return result


    def prepare_upload_root(self) -> Path:
        self.config.uploads_root.mkdir(parents=True, exist_ok=True)
        return self.config.uploads_root / f"upload-{uuid.uuid4().hex}"


    def cleanup_upload_root(self, upload_root: Path) -> dict[str, str] | None:
        try:
            resolved = upload_root.resolve()
            relative = resolved.relative_to(self.config.uploads_root.resolve())
            if len(relative.parts) != 1 or not relative.name.startswith(("upload-", "staged-")):
                raise ValueError("cleanup path is not an owned upload allocation")
            if resolved.is_dir():
                shutil.rmtree(resolved)
            else:
                resolved.unlink(missing_ok=True)
            return None
        except (OSError, ValueError) as exc:
            issue = {"code": "UploadCleanupFailed", "path": str(upload_root), "message": str(exc)}
            # A cleanup failure must not conceal the accepted install receipt or
            # replace the original failure. The owned path remains for ops cleanup.
            logging.getLogger("openocean_service").error("Upload cleanup pending: %s", issue)
            return issue


    def editor_description(self, plugin_id: str, plugin_version: str) -> dict:
        description = self.host_documents._host_command(
            {
                "command": "plugin_editor_description",
                "plugin_id": plugin_id,
                "plugin_version": plugin_version,
            }
        )
        return {"ok": True, **description}

    def inspect_plugin(self, plugin_id: str, plugin_version: str) -> dict:
        registry = _read_json_file(self.config.plugin_store_root / "registry.json", "plugin store registry")
        packages = registry.get("packages", [])
        if not isinstance(packages, list):
            raise ValueError("plugin store registry packages must be an array")

        selected: dict[str, Any] | None = None
        for entry in packages:
            if not isinstance(entry, dict):
                continue
            if entry.get("plugin_id") == plugin_id and entry.get("plugin_version") == plugin_version:
                selected = entry
                break
        if selected is None:
            raise KeyError(f"plugin not installed: {plugin_id}@{plugin_version}")

        install_root = Path(str(selected.get("install_root", ""))).resolve()
        try:
            install_root.relative_to(self.config.plugin_store_root.resolve())
        except ValueError as exc:
            raise ValueError("plugin install root escapes configured plugin store") from exc
        if not install_root.is_dir():
            raise FileNotFoundError(f"plugin install root not found: {install_root}")

        package_json = _read_json_file(install_root / "package.json", "package.json")
        manifest_json = _read_json_file(install_root / "manifest.json", "manifest.json")
        interfaces: list[dict[str, Any]] = []
        for item in package_json.get("interfaces", []):
            if not isinstance(item, dict):
                continue
            schema_id = str(item.get("schema_id", ""))
            interface_path = str(item.get("path", ""))
            interface_json = _read_json_file(
                _resolve_package_relative(install_root, interface_path, "interface"),
                f"interface {schema_id}",
            )
            editor_payload: dict[str, Any] = {}
            editor_path = Path("editor") / "payloads" / Path(interface_path).name
            editor_candidate = _resolve_package_relative(install_root, str(editor_path), "editor payload")
            if editor_candidate.is_file():
                editor_payload = _read_json_file(editor_candidate, f"editor payload {schema_id}")
            editor_yaml = ""
            editor_yaml_path = editor_path.with_suffix(".yaml")
            editor_yaml_candidate = _resolve_package_relative(install_root, str(editor_yaml_path), "editor payload yaml")
            if editor_yaml_candidate.is_file():
                editor_yaml = _read_text_file(editor_yaml_candidate, f"editor payload yaml {schema_id}")
            interfaces.append(
                {
                    "schema_id": schema_id,
                    "schema_version": str(item.get("schema_version", "")),
                    "interface_hash": str(item.get("interface_hash", "")),
                    "path": interface_path,
                    "interface_json": interface_json,
                    "editor_payload": editor_payload,
                    "editor_yaml": editor_yaml,
                }
            )
        sample_payload: dict[str, Any] = {}
        sample_payload_path = ""
        for relative in ("samples/test_payload.json", "samples/input.json"):
            candidate = _resolve_package_relative(install_root, relative, "sample payload")
            if candidate.is_file():
                sample_payload = _read_json_file(candidate, relative)
                sample_payload_path = relative
                break

        return {
            "ok": True,
            "plugin_id": plugin_id,
            "plugin_version": plugin_version,
            "install_root": str(install_root),
            "package_json": package_json,
            "manifest_json": manifest_json,
            "interfaces": interfaces,
            "sample_payload_json": sample_payload,
            "sample_payload_path": sample_payload_path,
        }


    def build_plugin_package(self, package_name: str, package_spec: dict[str, Any]) -> dict:
        builder = self.config.plugin_builder_path
        if builder is None or not builder.is_file():
            raise AppHostError("openocean_plugin_builder is not available")
        if package_spec.get("format") != "openocean.plugin_package_spec.v1":
            raise AppHostError("package_spec format must be openocean.plugin_package_spec.v1")
        root = self.config.plugin_builds_root / f"{package_name}-{uuid.uuid4().hex}"
        root.mkdir(parents=True, exist_ok=False)
        spec_path = root / "package-spec.json"
        output_path = root / f"{package_name}.apkg"
        spec_path.write_text(json.dumps(package_spec, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
        try:
            result = run_process(
                [str(builder), "build", "--spec", str(spec_path), "--output", str(output_path)],
                self.config.command_timeout_seconds,
                self.config.max_stdout_bytes,
                self.config.max_stderr_bytes,
            )
        except ProcessExecutionError as exc:
            raise AppHostError(str(exc)) from exc
        if result.returncode != 0 or result.stdout_truncated or result.stderr_truncated:
            raise AppHostError(
                f"plugin builder failed ({result.returncode}): {result.stderr.strip() or result.stdout.strip()}"
            )
        if not output_path.is_file():
            raise AppHostError("plugin builder reported success without producing an .apkg")
        return {"ok": True, "package_path": str(output_path), "builder_stdout": result.stdout.strip()}


    def list_blueprint_node_templates(self, project_id: str = "") -> dict:
        payload = {"command": "list_blueprint_node_templates"}
        if project_id:
            payload["project_id"] = project_id
        command = self.host_documents._host_command(payload)
        return {
            "ok": True,
            "template_count": int(command.get("template_count", 0)),
            "templates": command.get("templates", []),
        }


    def recommend_adapters(self, source_schema_id: str, target_schema_id: str) -> dict:
        command = self.host_documents._host_command({
            "command": "recommend_adapters",
            "source_schema_id": source_schema_id,
            "target_schema_id": target_schema_id,
        })
        return {
            "ok": True,
            "recommendation_count": int(command.get("recommendation_count", 0)),
            "recommendations": command.get("recommendations", []),
        }

