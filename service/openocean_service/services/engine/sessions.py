from __future__ import annotations

import json

from openocean_service.adapters.app_host import AppHostError
from openocean_service.state.memory_store import SessionRecord

from .documents import _json_text, _json_value
from .transactions import session_transaction as _session_transaction


class SessionsService:
    def __init__(self, *, host_documents, store, transactions):
        self.host_documents = host_documents
        self.store = store
        self.transactions = transactions

    @_session_transaction
    def bind_session_to_asset(self, session_id: str, project_id: str, asset_id: str) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        project = self.host_documents._host_command({"command": "project_status", "project_id": project_id})
        self.host_documents._host_command(
            {
                "command": "bind_session_to_asset",
                "session_id": self.host_documents._host_session_id(session_id),
                "project_id": project_id,
                "asset_id": asset_id,
            }
        )
        self.host_documents._refresh_document_from_host(record)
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


    @_session_transaction
    def create_session(self, session_id: str | None = None) -> SessionRecord:
        record = self.store.create_session(session_id)
        try:
            self.host_documents._ensure_host_session(record)
            self.host_documents._refresh_document_from_host(record)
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
            self.host_documents._host_command({"command": "close_session", "session_id": self.host_documents._host_session_id(record.session_id)})
        except AppHostError as exc:
            if exc.status.get("code") != "InvalidArgument":
                raise
        self.store.delete_session(session_id)


    @_session_transaction
    def set_graph(self, session_id: str, graph_json: dict | str) -> SessionRecord:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        text = _json_text(graph_json)
        self.host_documents._ensure_host_session(record)
        self.host_documents._host_command(
            {
                "command": "set_graph_json",
                "session_id": self.host_documents._host_session_id(session_id),
                "graph_json": text,
            }
        )
        self.host_documents._refresh_document_from_host(record)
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
        self.host_documents._reject_graph_edit_if_active(record)
        text = _json_text(blueprint_document_json)
        self.host_documents._ensure_host_session(record)
        self.host_documents._host_command(
            {
                "command": "set_blueprint_document_json",
                "session_id": self.host_documents._host_session_id(session_id),
                "blueprint_document_json": text,
            }
        )
        self.host_documents._refresh_document_from_host(record)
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
    def load_installed_sample(self, session_id: str, plugin_id: str, plugin_version: str, node_id: str) -> SessionRecord:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._host_command(
            {
                "command": "load_installed_sample",
                "session_id": self.host_documents._host_session_id(session_id),
                "plugin_id": plugin_id,
                "plugin_version": plugin_version,
                "node_id": node_id,
            }
        )
        self.host_documents._refresh_document_from_host(record)
        record.sample_plugin_id = plugin_id
        record.sample_plugin_version = plugin_version
        record.sample_node_id = node_id
        return self.store.save_session(record)


