from __future__ import annotations

import json
import logging
import shutil
import uuid
from pathlib import Path
from functools import wraps
from threading import Lock, RLock
from typing import Any

from openocean_service.adapters.app_host import AppHostAdapter, AppHostError
from openocean_service.adapters.interactive_app_host import InteractiveAppHostAdapter
from openocean_service.adapters.process import ProcessExecutionError, run_process
from openocean_service.config import ServiceConfig
from openocean_service.services.path_guard import validate_apkg_path
from openocean_service.state.event_ring import EventRing
from openocean_service.state.memory_store import (
    FileBackedStateStore,
    RunRecord,
    SessionRecord,
)


def _json_text(value: dict | str) -> str:
    if isinstance(value, str):
        json.loads(value)
        return value
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def _json_value(text: str) -> dict | str:
    parsed = json.loads(text)
    return parsed if isinstance(parsed, dict) else text


def _read_json_file(path: Path, label: str, max_bytes: int = 512 * 1024) -> dict[str, Any]:
    if not path.is_file():
        raise FileNotFoundError(f"{label} not found: {path}")
    if path.stat().st_size > max_bytes:
        raise ValueError(f"{label} is too large")
    parsed = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(parsed, dict):
        raise ValueError(f"{label} must be a JSON object")
    return parsed


def _read_text_file(path: Path, label: str, max_bytes: int = 512 * 1024) -> str:
    if not path.is_file():
        raise FileNotFoundError(f"{label} not found: {path}")
    if path.stat().st_size > max_bytes:
        raise ValueError(f"{label} is too large")
    return path.read_text(encoding="utf-8")


def _resolve_package_relative(install_root: Path, relative_path: str, label: str) -> Path:
    if not relative_path:
        raise ValueError(f"{label} path is empty")
    path = (install_root / relative_path).resolve()
    try:
        path.relative_to(install_root)
    except ValueError as exc:
        raise ValueError(f"{label} path escapes plugin install root") from exc
    return path


def _session_transaction(method):
    """Keep a session's read/host mutation/persist sequence atomic across requests."""
    @wraps(method)
    def serialized(self, session_id=None, *args, **kwargs):
        with self._session_lock(session_id):
            return method(self, session_id, *args, **kwargs)
    return serialized


class EngineService:
    def __init__(
        self,
        config: ServiceConfig,
        adapter: AppHostAdapter | None = None,
        store: FileBackedStateStore | None = None,
        events: EventRing | None = None,
        logger: logging.Logger | None = None,
    ) -> None:
        self.config = config
        self.logger = logger or logging.getLogger("openocean_service")
        self.adapter = adapter or InteractiveAppHostAdapter(config, self.logger)
        self.store = store or FileBackedStateStore(config)
        self.events = events or EventRing()
        self._session_locks_guard = Lock()
        self._session_locks: dict[str, Any] = {}

    def _session_lock(self, session_id: str):
        with self._session_locks_guard:
            return self._session_locks.setdefault(session_id, RLock())

    def health(self) -> dict:
        return {
            "ok": True,
            "service": "openocean_fastapi_service",
            "app_host_path": str(self.config.app_host_path),
            "workspace_root": str(self.config.workspace_root),
            "plugin_store_root": str(self.config.plugin_store_root),
        }

    def app_control_contract(self) -> dict:
        command = self._host_command({"command": "list_control_commands"})
        standalone = getattr(self.adapter, "app_host_contract", {})
        return {
            "app_control_contract_version": str(command.get("contract_version", "")),
            "app_host_commands": command.get("commands", []),
            "framework_version": str(standalone.get("framework_version", "unknown")),
            "framework_source_commit": str(standalone.get("source_commit", "unknown")),
        }

    def project_command(self, payload: dict) -> dict:
        """Forward project authoring commands; C++ remains the only project fact source."""
        return self._host_command(payload)

    @_session_transaction
    def bind_session_to_asset(self, session_id: str, project_id: str, asset_id: str) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        project = self._host_command({"command": "project_status", "project_id": project_id})
        self._host_command(
            {
                "command": "bind_session_to_asset",
                "session_id": self._host_session_id(session_id),
                "project_id": project_id,
                "asset_id": asset_id,
            }
        )
        self._refresh_document_from_host(record)
        document = json.loads(record.blueprint_document_json)
        record.project_id = project_id
        project_summary = project.get("project", {})
        record.project_root_locator = str(project_summary.get("root", ""))
        record.asset_id = asset_id
        record.bound_asset_revision = int(document.get("revision", record.graph_revision))
        record.bound_asset_digest = str(document.get("content_digest", ""))
        self.store.save_session(record)
        return {
            "ok": True,
            "session_id": session_id,
            "project_id": project_id,
            "asset_id": asset_id,
            "graph_revision": record.graph_revision,
            "content_digest": record.bound_asset_digest,
        }

    def resource_status(self) -> dict:
        result = self._host_command({"command": "resource_status"})
        def observation(value: object) -> dict:
            fields = dict(value) if isinstance(value, dict) else {}
            fields["active_process_leases"] = int(fields.pop("active_worker_leases", 0))
            return fields

        return {
            "ok": True,
            "quiescent": bool(result.get("quiescent", False)),
            "status": result.get("status", {}),
            "current": observation(result.get("current")),
            "peak": observation(result.get("peak")),
            "sample_count": int(result.get("sample_count", 0)),
            "dropped_count": int(result.get("dropped_samples", 0)),
        }

    def list_plugins(self) -> dict:
        result = self.adapter.probe()
        return {
            "ok": bool(result.get("ok", False)),
            "packages": result.get("packages", []),
            "package_count": int(result.get("package_count", 0)),
        }

    def install_plugin(self, apkg_path: str, mode: str = "reject") -> dict:
        apkg = validate_apkg_path(apkg_path)
        command = self._host_command(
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
        command = self._host_command(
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
        if apkg.is_file():
            shutil.copy2(apkg, staged)
        else:
            shutil.copytree(apkg, staged)
        return self.install_plugin(str(staged))

    def prepare_upload_root(self) -> Path:
        self.config.uploads_root.mkdir(parents=True, exist_ok=True)
        return self.config.uploads_root / f"upload-{uuid.uuid4().hex}"

    def cleanup_upload_root(self, upload_root: Path) -> None:
        try:
            resolved = upload_root.resolve()
            resolved.relative_to(self.config.uploads_root.resolve())
        except ValueError:
            return
        shutil.rmtree(resolved, ignore_errors=True)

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

    def list_blueprint_node_templates(self, project_id: str = "") -> dict:
        payload = {"command": "list_blueprint_node_templates"}
        if project_id:
            payload["project_id"] = project_id
        command = self._host_command(payload)
        return {
            "ok": True,
            "template_count": int(command.get("template_count", 0)),
            "templates": command.get("templates", []),
        }

    @_session_transaction
    def create_session(self, session_id: str | None = None) -> SessionRecord:
        record = self.store.create_session(session_id)
        try:
            self._ensure_host_session(record)
            self._refresh_document_from_host(record)
            self.store.save_session(record)
        except Exception:
            self.store.delete_session(record.session_id)
            raise
        return record

    def list_sessions(self) -> list[SessionRecord]:
        return self.store.list_sessions()

    @_session_transaction
    def delete_session(self, session_id: str) -> None:
        record = self.store.get_session(session_id)
        try:
            self._host_command({"command": "close_session", "session_id": self._host_session_id(record.session_id)})
        except AppHostError as exc:
            if exc.status.get("code") != "InvalidArgument":
                raise
        self.store.delete_session(session_id)

    @_session_transaction
    def set_graph(self, session_id: str, graph_json: dict | str) -> SessionRecord:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        text = _json_text(graph_json)
        self._ensure_host_session(record)
        self._host_command(
            {
                "command": "set_graph_json",
                "session_id": self._host_session_id(session_id),
                "graph_json": text,
            }
        )
        self._refresh_document_from_host(record)
        record.lifecycle = "idle"
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        return self.store.save_session(record)

    @_session_transaction
    def get_graph(self, session_id: str) -> dict:
        record = self.store.get_session(session_id)
        return {
            "ok": True,
            "session_id": record.session_id,
            "graph_revision": record.graph_revision,
            "graph_json": _json_value(record.graph_json),
        }

    @_session_transaction
    def set_blueprint_document(
        self,
        session_id: str,
        blueprint_document_json: dict | str,
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        text = _json_text(blueprint_document_json)
        self._ensure_host_session(record)
        self._host_command(
            {
                "command": "set_blueprint_document_json",
                "session_id": self._host_session_id(session_id),
                "blueprint_document_json": text,
            }
        )
        self._refresh_document_from_host(record)
        record.lifecycle = "idle"
        self.store.save_session(record)
        return self.get_blueprint_document(session_id)

    @_session_transaction
    def get_blueprint_document(self, session_id: str) -> dict:
        record = self.store.get_session(session_id)
        return {
            "ok": True,
            "session_id": record.session_id,
            "graph_revision": record.graph_revision,
            "blueprint_document_json": _json_value(record.blueprint_document_json),
            "graph_json": _json_value(record.graph_json),
        }

    @_session_transaction
    def apply_graph_patch(
        self,
        session_id: str,
        operations: list[dict],
        expected_revision: int | None = None,
    ) -> SessionRecord:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "apply_graph_patch",
            "session_id": self._host_session_id(session_id),
            "operations": operations,
        }
        payload["expected_revision"] = (
            record.graph_revision if expected_revision is None else expected_revision
        )
        self._host_command(payload)
        self._refresh_document_from_host(record)
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        return self.store.save_session(record)

    @_session_transaction
    def create_socket_control(
        self,
        session_id: str,
        target_node_id: str,
        target_pin_id: str,
        target_field: str,
        control_kind: str | None,
        value: Any | None,
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "create_value_control_for_socket",
            "session_id": self._host_session_id(session_id),
            "target_node_id": target_node_id,
            "target_pin_id": target_pin_id,
            "target_field": target_field,
        }
        if control_kind:
            payload["control_kind"] = control_kind
        if value is not None:
            payload["value"] = value
        command = self._host_command(payload)
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def create_socket_sink(
        self,
        session_id: str,
        source_node_id: str,
        source_pin_id: str,
        source_field: str,
        sink_kind: str,
        path: str | None,
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "create_sink_for_socket",
            "session_id": self._host_session_id(session_id),
            "source_node_id": source_node_id,
            "source_pin_id": source_pin_id,
            "source_field": source_field,
            "sink_kind": sink_kind,
        }
        if path:
            payload["path"] = path
        command = self._host_command(payload)
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def create_node_from_template(
        self, session_id: str, template_id: str, position_x: float, position_y: float
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "create_node_from_template",
            "session_id": self._host_session_id(session_id),
            "template_id": template_id,
            "position_x": position_x,
            "position_y": position_y,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def update_plugin_reference(self, session_id: str, node_id: str,
                                template_id: str, expected_revision: int) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "update_node_plugin_reference", "session_id": self._host_session_id(session_id),
            "node_id": node_id, "template_id": template_id, "expected_revision": expected_revision,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def set_graph_execution_model(
        self,
        session_id: str,
        execution_model: str,
        expected_revision: int | None = None,
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "set_graph_execution_model",
            "session_id": self._host_session_id(session_id),
            "execution_model": execution_model,
        }
        if expected_revision is not None:
            payload["expected_revision"] = expected_revision
        self._host_command(payload)
        self._refresh_document_from_host(record)
        record.lifecycle = "idle"
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        self.store.save_session(record)
        return self.get_blueprint_document(session_id)

    @_session_transaction
    def create_flow_node(
        self, session_id: str, kind: str, position_x: float, position_y: float
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "create_flow_node",
            "session_id": self._host_session_id(session_id),
            "kind": kind,
            "position_x": position_x,
            "position_y": position_y,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def connect_exec_sockets(self, session_id: str, connection: dict[str, Any]) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "connect_exec_sockets",
            "session_id": self._host_session_id(session_id),
            **connection,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def connect_blueprint_sockets(self, session_id: str, connection: dict[str, Any]) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "connect_blueprint_sockets",
            "session_id": self._host_session_id(session_id),
            **connection,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def connect_compatible_fields(
        self, session_id: str, source_node_id: str, target_node_id: str
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "connect_compatible_fields",
            "session_id": self._host_session_id(session_id),
            "source_node_id": source_node_id,
            "target_node_id": target_node_id,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def update_node_field_value(
        self, session_id: str, node_id: str, pin_id: str, field_path: str, value: Any
    ) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "update_node_field_value",
            "session_id": self._host_session_id(session_id),
            "node_id": node_id,
            "pin_id": pin_id,
            "field_path": field_path,
            "value": value,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def remove_blueprint_connection(self, session_id: str, edge_id: str) -> dict:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        command = self._host_command({
            "command": "remove_blueprint_connection",
            "session_id": self._host_session_id(session_id),
            "edge_id": edge_id,
        })
        return self._save_graph_mutation(record, command)

    @_session_transaction
    def load_installed_sample(self, session_id: str, plugin_id: str, plugin_version: str, node_id: str) -> SessionRecord:
        record = self.store.get_session(session_id)
        self._reject_graph_edit_if_active(record)
        self._ensure_host_session(record)
        self._host_command(
            {
                "command": "load_installed_sample",
                "session_id": self._host_session_id(session_id),
                "plugin_id": plugin_id,
                "plugin_version": plugin_version,
                "node_id": node_id,
            }
        )
        self._refresh_document_from_host(record)
        record.sample_plugin_id = plugin_id
        record.sample_plugin_version = plugin_version
        record.sample_node_id = node_id
        return self.store.save_session(record)

    @_session_transaction
    def validate_graph(self, session_id: str) -> dict:
        record = self.store.get_session(session_id)
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        result = self._host_command(
            {"command": "validate_graph", "session_id": self._host_session_id(session_id)}
        )
        return {"ok": True, **result}

    @_session_transaction
    def start_run(
        self, session_id: str, run_id: str | None, workflow_name: str,
        write_report: bool, write_trace: bool = False,
        external_event_mode: str = "disabled",
        external_event_log: str = "", checkpoint: str = "",
    ) -> RunRecord:
        record = self.store.get_session(session_id)
        if record.active_run_id:
            raise ValueError("session already has an active run")
        self._ensure_host_session(record)
        run = self.store.create_run(run_id, session_id)
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        report_rel = f"service_state/runs/{run.run_id}/report.html"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
        run.report_path = str(self.config.workspace_root / report_rel) if write_report else ""
        self._sync_graph_or_sample_to_host(record)
        try:
            command = {
                    "command": "start_run",
                    "session_id": self._host_session_id(session_id),
                    "run_id": run.run_id,
                    "workflow_name": workflow_name,
                    "snapshot": snapshot_rel,
                    "report": report_rel,
                    "write_report": write_report,
                    "write_trace": write_trace,
                }
            if external_event_mode != "disabled" or external_event_log or checkpoint:
                command["simulation"] = {
                    "external_event_mode": external_event_mode,
                    "external_event_log": external_event_log,
                    "checkpoint": checkpoint,
                }
            self._host_command(command)
        except Exception:
            run.lifecycle = "failed"
            self.store.save_run(run)
            raise
        record.lifecycle = "running"
        record.active_run_id = run.run_id
        self.store.save_session(record)
        self.store.save_run(run)
        self.events.push(run.run_id, "service.run.started", "run accepted by FastAPI service")
        self.logger.info("service run started run_id=%s session_id=%s", run.run_id, session_id)
        return run

    def get_run(self, run_id: str) -> RunRecord:
        run = self.store.get_run(run_id)
        return self._sync_run_status(run)

    @_session_transaction
    def start_debug_run(self, session_id: str, request: dict) -> dict:
        record = self.store.get_session(session_id)
        if record.active_run_id:
            raise ValueError("session already has an active run")
        self._ensure_host_session(record)
        self._sync_graph_or_sample_to_host(record)
        run = self.store.create_run(request.get("run_id"), session_id)
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        command = {
            "command": "start_debug_run",
            "session_id": self._host_session_id(session_id),
            "run_id": run.run_id,
            "workflow_name": request.get("workflow_name", ""),
            "snapshot": snapshot_rel,
            "debug_session_id": request.get("debug_session_id", ""),
            "breakpoints": request.get("breakpoints", []),
            "watches": request.get("watches", []),
            "pause_timeout_ms": request.get("pause_timeout_ms", 1_800_000),
            "write_trace": request.get("write_trace", False),
        }

        result = self._host_command(command)
        debug_id = result.get("debug_session_id") or f"debug.{run.run_id}"
        run.lifecycle = "running"
        run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
        self.store.save_run(run)
        record.lifecycle = "running"
        record.active_run_id = run.run_id
        self.store.save_session(record)
        return {"ok": True, "debug_session_id": debug_id,
                "debug": {"state": "running", "run_id": run.run_id}}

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

    def recommend_adapters(self, source_schema_id: str, target_schema_id: str) -> dict:
        command = self._host_command({
            "command": "recommend_adapters",
            "source_schema_id": source_schema_id,
            "target_schema_id": target_schema_id,
        })
        return {
            "ok": True,
            "recommendation_count": int(command.get("recommendation_count", 0)),
            "recommendations": command.get("recommendations", []),
        }

    def debug_command(self, debug_session_id: str, command: str,
                      payload: dict | None = None) -> dict:
        result = self._host_command({"command": command,
                                     "debug_session_id": debug_session_id,
                                     **(payload or {})})
        return {"ok": True, "debug_session_id": debug_session_id,
                "debug": result.get("debug", result)}

    def events_since(self, run_id: str, sequence: int) -> dict:
        self.store.get_run(run_id)
        try:
            data = self._host_command(
                {"command": "events_since", "run_id": run_id, "sequence": sequence}
            )
            data["ok"] = True
            data["run_id"] = run_id
            return data
        except AppHostError:
            data = self.events.since(run_id, sequence)
            data["ok"] = True
            data["run_id"] = run_id
            return data

    def trace_summary(self, run_id: str) -> dict:
        self.store.get_run(run_id)
        data = self._host_command({"command": "trace_summary", "run_id": run_id})
        return {"ok": True, "run_id": run_id, "summary": data["summary"]}

    def trace_events(
        self,
        run_id: str,
        *,
        after_sequence: int,
        limit: int,
        channels: list[str],
        node_id: str,
        event_name: str,
    ) -> dict:
        self.store.get_run(run_id)
        command: dict[str, Any] = {
            "command": "trace_events",
            "run_id": run_id,
            "after_sequence": after_sequence,
            "limit": limit,
            "channels": channels,
        }
        if node_id:
            command["node_id"] = node_id
        if event_name:
            command["event_name"] = event_name
        data = self._host_command(command)
        return {"ok": True, "run_id": run_id, **data}

    def request_pause(self, run_id: str, reason: str) -> RunRecord:
        run = self.store.get_run(run_id)
        self._host_command({"command": "request_pause", "run_id": run_id, "reason": reason})
        run.lifecycle = "pausing"
        run.status = None
        self.store.save_run(run)
        session = self.store.get_session(run.session_id)
        session.lifecycle = "pausing"
        session.active_run_id = run_id
        self.store.save_session(session)
        self.events.push(run_id, "service.run.pause_requested", reason)
        return run

    def request_cancel(self, run_id: str) -> RunRecord:
        run = self.store.get_run(run_id)
        self._host_command({"command": "request_cancel", "run_id": run_id})
        run.lifecycle = "cancelled"
        self.store.save_run(run)
        session = self.store.get_session(run.session_id)
        session.lifecycle = "cancelled"
        session.active_run_id = run_id
        self.store.save_session(session)
        self.events.push(run_id, "service.run.cancel_requested", "cancel requested")
        return run

    def submit_external_event(self, run_id: str, event: dict) -> dict:
        self.store.get_run(run_id)
        result = self._host_command(
            {"command": "submit_external_event", "run_id": run_id, **event}
        )
        return {"ok": True, "run_id": run_id, **result}

    def close_external_event_input(self, run_id: str) -> dict:
        self.store.get_run(run_id)
        result = self._host_command(
            {"command": "close_external_event_input", "run_id": run_id}
        )
        return {"ok": True, "run_id": run_id, **result}

    def simulation_status(self, run_id: str) -> dict:
        self.store.get_run(run_id)
        result = self._host_command({"command": "simulation_status", "run_id": run_id})
        return {"ok": True, "run_id": run_id, **result}

    def resume_run(self, run_id: str, new_run_id: str | None, workflow_name: str, write_report: bool) -> RunRecord:
        paused = self._sync_run_status(self.store.get_run(run_id))
        if paused.lifecycle != "paused":
            raise ValueError("resume requires a paused run")
        if not paused.snapshot_path:
            raise ValueError("resume requires paused run snapshot_path")
        session = self.store.get_session(paused.session_id)
        run = self.store.create_run(new_run_id, paused.session_id)
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        report_rel = f"service_state/runs/{run.run_id}/report.html"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
        run.report_path = str(self.config.workspace_root / report_rel) if write_report else ""
        self._host_command(
            {
                "command": "resume_run",
                "session_id": self._host_session_id(paused.session_id),
                "run_id": run.run_id,
                "workflow_name": workflow_name,
                "snapshot": snapshot_rel,
                "report": report_rel,
                "resume_snapshot": paused.snapshot_path,
                "write_report": write_report,
            }
        )
        session.lifecycle = "running"
        session.active_run_id = run.run_id
        self.store.save_session(session)
        self.store.save_run(run)
        self.events.push(run.run_id, "service.run.resumed", f"resumed from {run_id}")
        return run

    def read_snapshot(self, run_id: str) -> tuple[Path, str]:
        run = self.store.get_run(run_id)
        return self._read_run_file(run.snapshot_path, "snapshot")

    def read_report(self, run_id: str) -> tuple[Path, str]:
        run = self.store.get_run(run_id)
        return self._read_run_file(run.report_path, "report")

    def _run_background(self, session: SessionRecord, run: RunRecord, workflow_name: str, write_report: bool) -> None:
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        report_rel = f"service_state/runs/{run.run_id}/report.html"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        commands = [
            {"command": "create_session", "session_id": self._host_session_id(session.session_id)},
        ]
        try:
            persisted_document = json.loads(session.blueprint_document_json)
        except json.JSONDecodeError:
            persisted_document = {}
        if isinstance(persisted_document, dict) and persisted_document.get("format") == "openocean.blueprint_document":
            commands.append(
                {
                    "command": "set_blueprint_document_json",
                    "session_id": self._host_session_id(session.session_id),
                    "blueprint_document_json": session.blueprint_document_json,
                }
            )
        elif session.sample_plugin_id:
            commands.append(
                {
                    "command": "load_installed_sample",
                    "session_id": self._host_session_id(session.session_id),
                    "plugin_id": session.sample_plugin_id,
                    "plugin_version": session.sample_plugin_version,
                    "node_id": session.sample_node_id or "sample_node",
                }
            )
        else:
            commands.append(
                {
                    "command": "set_graph_json",
                    "session_id": self._host_session_id(session.session_id),
                    "graph_json": session.graph_json,
                }
            )
        commands.extend([
            {
                "command": "run_blocking",
                "session_id": self._host_session_id(session.session_id),
                "run_id": run.run_id,
                "workflow_name": workflow_name,
                "snapshot": snapshot_rel,
                "report": report_rel,
                "write_report": write_report,
            },
            {"command": "events_since", "run_id": run.run_id, "sequence": 0},
            {"command": "run_status", "run_id": run.run_id},
        ])
        try:
            result = self.adapter.scenario(commands, name=f"run_{run.run_id}").result
            run.result = result
            run_command_index = 2
            run_ok = result["commands"][run_command_index].get("run_ok", False)
            run.lifecycle = "completed" if run_ok else "failed"
            run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
            run.report_path = str(self.config.workspace_root / report_rel)
            self.events.push(run.run_id, "service.run.completed", run.lifecycle)
            self.logger.info(
                "service run completed run_id=%s session_id=%s lifecycle=%s",
                run.run_id,
                session.session_id,
                run.lifecycle,
            )
        except Exception as exc:  # noqa: BLE001 - service boundary converts unknown failures.
            run.lifecycle = "failed"
            status = getattr(exc, "status", None)
            run.status = status or {
                "code": "ServiceRunFailed",
                "message": str(exc),
                "field_path": "run",
                "suggestion": "Inspect FastAPI service logs and app_host output.",
            }
            self.events.push(run.run_id, "service.run.failed", run.status.get("message", "failed"))
            self.logger.warning(
                "service run failed run_id=%s session_id=%s status_code=%s",
                run.run_id,
                session.session_id,
                run.status.get("code", "Unknown"),
            )
        finally:
            self.store.save_run(run)
            try:
                current = self.store.get_session(session.session_id)
                if current.active_run_id == run.run_id:
                    current.active_run_id = ""
                    current.lifecycle = "idle" if run.lifecycle == "completed" else run.lifecycle
                    self.store.save_session(current)
            except KeyError:
                pass

    def _read_run_file(self, path_text: str, label: str) -> tuple[Path, str]:
        if not path_text:
            raise FileNotFoundError(f"{label} path is empty")
        path = Path(path_text).resolve()
        path.relative_to(self.config.workspace_root)
        if not path.is_file():
            raise FileNotFoundError(f"{label} file not found: {path}")
        return path, path.read_text(encoding="utf-8", errors="replace")

    def _host_command(self, payload: dict) -> dict:
        command = getattr(self.adapter, "command", None)
        if command is not None:
            return command(payload)
        result = self.adapter.scenario([payload], name=payload.get("command", "command")).result
        return result["commands"][0]

    def _save_graph_mutation(self, record: SessionRecord, command: dict) -> dict:
        mutation = command.get("mutation", {})
        if not isinstance(mutation, dict):
            raise ValueError("app_host socket mutation response is malformed")
        self._refresh_document_from_host(record)
        record.lifecycle = "idle"
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        self.store.save_session(record)
        return {
            "ok": True,
            "session_id": record.session_id,
            "graph_revision": record.graph_revision,
            "created_node_id": str(mutation.get("created_node_id", "")),
            "created_edge_id": str(mutation.get("created_edge_id", "")),
            "updated_node_id": str(mutation.get("updated_node_id", "")),
            "affected_binding_count": int(mutation.get("affected_binding_count", 0)),
            "graph_json": _json_value(record.graph_json),
        }

    def _ensure_host_session(self, record: SessionRecord) -> None:
        try:
            self._host_command(
                {"command": "create_session", "session_id": self._host_session_id(record.session_id)}
            )
        except AppHostError as exc:
            if exc.status.get("code") == "InvalidArgument" and "already exists" in exc.status.get("message", ""):
                return
            raise

    def _sync_graph_or_sample_to_host(self, record: SessionRecord) -> None:
        self._ensure_host_session(record)
        if record.project_id and record.asset_id:
            try:
                self._host_command({"command": "project_status", "project_id": record.project_id})
            except AppHostError as exc:
                if exc.status.get("code") != "FileNotFound" or not record.project_root_locator:
                    raise
                self._host_command(
                    {
                        "command": "open_project",
                        "project_root": record.project_root_locator,
                        "mode": "read_write",
                    }
                )
            self._host_command(
                {
                    "command": "bind_session_to_asset",
                    "session_id": self._host_session_id(record.session_id),
                    "project_id": record.project_id,
                    "asset_id": record.asset_id,
                }
            )
            self._refresh_document_from_host(record)
            return
        try:
            document = json.loads(record.blueprint_document_json)
        except json.JSONDecodeError:
            document = {}
        if isinstance(document, dict) and document.get("format") == "openocean.blueprint_document":
            self._host_command(
                {
                    "command": "set_blueprint_document_json",
                    "session_id": self._host_session_id(record.session_id),
                    "blueprint_document_json": record.blueprint_document_json,
                }
            )
            return
        if record.sample_plugin_id:
            self._host_command(
                {
                    "command": "load_installed_sample",
                    "session_id": self._host_session_id(record.session_id),
                    "plugin_id": record.sample_plugin_id,
                    "plugin_version": record.sample_plugin_version,
                    "node_id": record.sample_node_id or "sample_node",
                }
            )
            return
        self._host_command(
            {
                "command": "set_graph_json",
                "session_id": self._host_session_id(record.session_id),
                "graph_json": record.graph_json,
            }
        )

    def _refresh_document_from_host(self, record: SessionRecord) -> None:
        exported = self._host_command(
            {
                "command": "export_blueprint_document_json",
                "session_id": self._host_session_id(record.session_id),
            }
        )
        text = exported.get("blueprint_document_json", "")
        if not isinstance(text, str) or not text:
            raise ValueError("app_host did not return Blueprint document JSON")
        document = json.loads(text)
        if not isinstance(document, dict) or document.get("format") != "openocean.blueprint_document":
            raise ValueError("app_host returned an invalid Blueprint document")
        graph = document.get("graph")
        if not isinstance(graph, dict):
            raise ValueError("Blueprint document graph must be an object")
        record.blueprint_document_json = text
        record.graph_json = json.dumps(graph, ensure_ascii=False, separators=(",", ":"))
        record.graph_revision = int(document.get("revision", 0))

    @staticmethod
    def _reject_graph_edit_if_active(record: SessionRecord) -> None:
        if record.active_run_id or record.lifecycle in {"running", "pausing", "paused"}:
            raise ValueError("session graph cannot be modified while a run is active")

    def _sync_run_status(self, run: RunRecord) -> RunRecord:
        if run.lifecycle in {"completed", "failed"}:
            return run
        try:
            data = self._host_command({"command": "run_status", "run_id": run.run_id})
        except AppHostError:
            return run
        result = data.get("result", {})
        if not isinstance(result, dict):
            return run
        lifecycle = result.get("lifecycle", run.lifecycle)
        if isinstance(lifecycle, str):
            run.lifecycle = lifecycle
        run.result = {"result": result, "run_ok": data.get("run_ok", False)}
        if result.get("snapshot_path"):
            run.snapshot_path = result["snapshot_path"]
        if result.get("report_path"):
            run.report_path = result["report_path"]
        self.store.save_run(run)
        self._sync_session_after_run(run)
        return run

    def _sync_session_after_run(self, run: RunRecord) -> None:
        with self._session_lock(run.session_id):
            try:
                session = self.store.get_session(run.session_id)
            except KeyError:
                return
            terminal = {"completed", "failed", "cancelled"}
            if run.lifecycle in terminal and session.active_run_id == run.run_id:
                session.active_run_id = ""
                session.lifecycle = "idle" if run.lifecycle == "completed" else run.lifecycle
                self.store.save_session(session)
                return
            if run.lifecycle == "paused":
                session.lifecycle = "paused"
                session.active_run_id = run.run_id
                self.store.save_session(session)

    @staticmethod
    def _host_session_id(session_id: str) -> str:
        return f"host.{session_id}"
