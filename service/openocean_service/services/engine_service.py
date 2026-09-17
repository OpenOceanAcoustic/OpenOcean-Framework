from __future__ import annotations

import logging
import hashlib
import json
import os
from pathlib import Path
import threading
from typing import Any

from openocean_service.adapters.app_host import AppHostAdapter
from openocean_service.adapters.interactive_app_host import InteractiveAppHostAdapter
from openocean_service.config import ServiceConfig
from openocean_service.state.event_ring import EventRing
from openocean_service.state.memory_store import (
    FileBackedStateStore,
    RunRecord,
    SessionRecord,
)


from .engine.transactions import SessionTransactions
from .engine.host_documents import HostDocumentsService
from .engine.plugins import PluginsService
from .engine.sessions import SessionsService
from .engine.graph_editing import GraphEditingService
from .engine.runs import RunsService
from .engine.observation import ObservationService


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
        self.transactions = SessionTransactions()
        self.host_documents = HostDocumentsService(adapter=self.adapter, store=self.store)
        self.plugins = PluginsService(adapter=self.adapter, config=self.config, host_documents=self.host_documents)
        self.sessions = SessionsService(host_documents=self.host_documents, store=self.store, transactions=self.transactions)
        self.graph_editing = GraphEditingService(host_documents=self.host_documents, sessions=self.sessions, store=self.store, transactions=self.transactions)
        self.runs = RunsService(config=self.config, events=self.events, host_documents=self.host_documents, logger=self.logger, store=self.store, transactions=self.transactions)
        self.observation = ObservationService(config=self.config, events=self.events, host_documents=self.host_documents, store=self.store)
        self._view_state_lock = threading.Lock()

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

    def get_project_asset_view_state(self, project_id: str, asset_id: str) -> dict:
        path = self._project_view_state_path(project_id)
        with self._view_state_lock:
            states = self._read_project_view_states(path)
        return {"ok": True, "state": states.get(asset_id, {
            "viewport": {"x": 0.0, "y": 0.0, "zoom": 1.0},
            "collapsed_groups": [], "expanded_nodes": [], "selected_node_id": "",
        })}

    def put_project_asset_view_state(self, project_id: str, asset_id: str, state: dict) -> dict:
        path = self._project_view_state_path(project_id)
        with self._view_state_lock:
            states = self._read_project_view_states(path)
            states[asset_id] = state
            path.parent.mkdir(parents=True, exist_ok=True)
            temporary = path.with_suffix(".tmp")
            temporary.write_text(json.dumps(states, ensure_ascii=False, sort_keys=True), encoding="utf-8")
            os.replace(temporary, path)
        return {"ok": True, "state": state}

    def _project_view_state_path(self, project_id: str) -> Path:
        identity = hashlib.sha256(project_id.encode("utf-8")).hexdigest()
        return self.config.workspace_root / ".openocean" / "studio-view-state" / f"{identity}.json"

    @staticmethod
    def _read_project_view_states(path: Path) -> dict[str, dict]:
        if not path.exists():
            return {}
        try:
            value = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return {}
        return value if isinstance(value, dict) else {}


    def bind_session_to_asset(self, session_id: str, project_id: str, asset_id: str) -> dict:
        return self.sessions.bind_session_to_asset(session_id, project_id, asset_id)

    def resource_status(self) -> dict:
        return self.observation.resource_status()

    def list_plugins(self) -> dict:
        return self.plugins.list_plugins()

    def install_plugin(self, apkg_path: str, mode: str = "reject") -> dict:
        return self.plugins.install_plugin(apkg_path, mode)

    def uninstall_plugin(self, plugin_id: str, plugin_version: str) -> dict:
        return self.plugins.uninstall_plugin(plugin_id, plugin_version)

    def install_uploaded_apkg(self, uploaded_root: Path) -> dict:
        return self.plugins.install_uploaded_apkg(uploaded_root)

    def prepare_upload_root(self) -> Path:
        return self.plugins.prepare_upload_root()

    def cleanup_upload_root(self, upload_root: Path) -> dict[str, str] | None:
        return self.plugins.cleanup_upload_root(upload_root)

    def inspect_plugin(self, plugin_id: str, plugin_version: str) -> dict:
        return self.plugins.inspect_plugin(plugin_id, plugin_version)

    def list_blueprint_node_templates(self, project_id: str = "") -> dict:
        return self.plugins.list_blueprint_node_templates(project_id)

    def create_session(self, session_id: str | None = None) -> SessionRecord:
        return self.sessions.create_session(session_id)

    def list_sessions(self) -> list[SessionRecord]:
        return self.sessions.list_sessions()

    def delete_session(self, session_id: str) -> None:
        return self.sessions.delete_session(session_id)

    def set_graph(self, session_id: str, graph: dict) -> SessionRecord:
        return self.sessions.set_graph(session_id, graph)

    def get_graph(self, session_id: str) -> dict:
        return self.sessions.get_graph(session_id)

    def set_blueprint_document(
        self,
        session_id: str,
        blueprint_document: dict,
    ) -> dict:
        return self.sessions.set_blueprint_document(session_id, blueprint_document)

    def get_blueprint_document(self, session_id: str) -> dict:
        return self.sessions.get_blueprint_document(session_id)

    def apply_graph_patch(
        self,
        session_id: str,
        operations: list[dict],
        expected_revision: int | None = None,
    ) -> SessionRecord:
        return self.graph_editing.apply_graph_patch(session_id, operations, expected_revision)

    def create_socket_control(
        self,
        session_id: str,
        target_node_id: str,
        target_pin_id: str,
        target_path: list[str | int],
        control_kind: str | None,
        value: Any | None,
    ) -> dict:
        return self.graph_editing.create_socket_control(session_id, target_node_id, target_pin_id, target_path, control_kind, value)

    def create_socket_sink(
        self,
        session_id: str,
        source_node_id: str,
        source_pin_id: str,
        source_path: list[str | int],
        sink_kind: str,
        path: str | None,
    ) -> dict:
        return self.graph_editing.create_socket_sink(session_id, source_node_id, source_pin_id, source_path, sink_kind, path)

    def create_node_from_template(
        self, session_id: str, template_id: str, position_x: float, position_y: float, template_reference: dict | None = None
    ) -> dict:
        return self.graph_editing.create_node_from_template(session_id, template_id, position_x, position_y, template_reference)

    def update_plugin_reference(self, session_id: str, node_id: str,
                                template_id: str, expected_revision: int, template_reference: dict | None = None) -> dict:
        return self.graph_editing.update_plugin_reference(session_id, node_id, template_id, expected_revision, template_reference)

    def set_graph_execution_model(
        self,
        session_id: str,
        execution_model: str,
        expected_revision: int | None = None,
    ) -> dict:
        return self.graph_editing.set_graph_execution_model(session_id, execution_model, expected_revision)

    def create_flow_node(
        self, session_id: str, kind: str, position_x: float, position_y: float
    ) -> dict:
        return self.graph_editing.create_flow_node(session_id, kind, position_x, position_y)

    def connect_exec_sockets(self, session_id: str, connection: dict[str, Any]) -> dict:
        return self.graph_editing.connect_exec_sockets(session_id, connection)

    def connect_blueprint_sockets(self, session_id: str, connection: dict[str, Any]) -> dict:
        return self.graph_editing.connect_blueprint_sockets(session_id, connection)

    def connect_compatible_fields(
        self, session_id: str, source_node_id: str, target_node_id: str,
        expected_revision: int | None = None, selected_connections: list[dict] | None = None
    ) -> dict:
        return self.graph_editing.connect_compatible_fields(
            session_id, source_node_id, target_node_id, expected_revision, selected_connections)

    def update_node_field_value(
        self, session_id: str, node_id: str, pin_id: str, path: list[str | int], value: Any
    ) -> dict:
        return self.graph_editing.update_node_field_value(session_id, node_id, pin_id, path, value)

    def remove_blueprint_connection(self, session_id: str, edge_id: str) -> dict:
        return self.graph_editing.remove_blueprint_connection(session_id, edge_id)

    def load_installed_sample(self, session_id: str, plugin_id: str, plugin_version: str, node_id: str) -> SessionRecord:
        return self.sessions.load_installed_sample(session_id, plugin_id, plugin_version, node_id)

    def validate_graph(self, session_id: str) -> dict:
        return self.graph_editing.validate_graph(session_id)

    def start_run(
        self, session_id: str, run_id: str | None, workflow_name: str,
        write_report: bool, write_trace: bool = False,
        external_event_mode: str = "disabled",
        external_event_log: str = "", checkpoint: str = "",
    ) -> RunRecord:
        return self.runs.start_run(session_id, run_id, workflow_name, write_report, write_trace, external_event_mode, external_event_log, checkpoint)

    def get_run(self, run_id: str) -> RunRecord:
        return self.runs.get_run(run_id)

    def start_debug_run(self, session_id: str, request: dict) -> dict:
        return self.runs.start_debug_run(session_id, request)

    def build_plugin_package(self, package_name: str, package_spec: dict[str, Any]) -> dict:
        return self.plugins.build_plugin_package(package_name, package_spec)

    def recommend_adapters(self, source_schema_id: str, target_schema_id: str) -> dict:
        return self.plugins.recommend_adapters(source_schema_id, target_schema_id)

    def debug_command(self, debug_session_id: str, command: str,
                      payload: dict | None = None) -> dict:
        return self.observation.debug_command(debug_session_id, command, payload)

    def events_since(self, run_id: str, sequence: int, limit: int = 500) -> dict:
        return self.observation.events_since(run_id, sequence, limit)

    def trace_summary(self, run_id: str) -> dict:
        return self.observation.trace_summary(run_id)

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
        return self.observation.trace_events(run_id, after_sequence=after_sequence, limit=limit, channels=channels, node_id=node_id, event_name=event_name)

    def request_pause(self, run_id: str, reason: str) -> RunRecord:
        return self.runs.request_pause(run_id, reason)

    def request_cancel(self, run_id: str) -> RunRecord:
        return self.runs.request_cancel(run_id)

    def submit_external_event(self, run_id: str, event: dict) -> dict:
        return self.runs.submit_external_event(run_id, event)

    def close_external_event_input(self, run_id: str) -> dict:
        return self.runs.close_external_event_input(run_id)

    def simulation_status(self, run_id: str) -> dict:
        return self.runs.simulation_status(run_id)

    def resume_run(self, run_id: str, new_run_id: str | None, workflow_name: str, write_report: bool) -> RunRecord:
        return self.runs.resume_run(run_id, new_run_id, workflow_name, write_report)

    def read_preview(self, run_id: str, output_id: str) -> tuple[Path, dict]:
        return self.observation.read_preview(run_id, output_id)

    def read_snapshot(self, run_id: str) -> tuple[Path, dict]:
        return self.observation.read_snapshot(run_id)

    def read_report(self, run_id: str) -> tuple[Path, str]:
        return self.observation.read_report(run_id)

    def _read_run_file(self, path_text: str, label: str) -> tuple[Path, str]:
        return self.observation._read_run_file(path_text, label)

    def _host_command(self, payload: dict) -> dict:
        return self.host_documents._host_command(payload)

    def _save_graph_mutation(self, record: SessionRecord, command: dict) -> dict:
        return self.host_documents._save_graph_mutation(record, command)

    def _ensure_host_session(self, record: SessionRecord) -> None:
        return self.host_documents._ensure_host_session(record)

    def _sync_graph_or_sample_to_host(self, record: SessionRecord) -> None:
        return self.host_documents._sync_graph_or_sample_to_host(record)

    def _refresh_document_from_host(self, record: SessionRecord) -> None:
        return self.host_documents._refresh_document_from_host(record)

    @staticmethod
    def _reject_graph_edit_if_active(record: SessionRecord) -> None:
        return HostDocumentsService._reject_graph_edit_if_active(record)

    def _sync_run_status(self, run: RunRecord) -> RunRecord:
        return self.runs._sync_run_status(run)

    def _sync_session_after_run(self, run: RunRecord) -> None:
        return self.runs._sync_session_after_run(run)

    @staticmethod
    def _host_session_id(session_id: str) -> str:
        return HostDocumentsService._host_session_id(session_id)
