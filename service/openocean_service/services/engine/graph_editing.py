from __future__ import annotations

from openocean_service.models.structured import object_copy

from typing import Any

from openocean_service.state.memory_store import SessionRecord

from .transactions import session_transaction as _session_transaction


class GraphEditingService:
    def __init__(self, *, host_documents, sessions, store, transactions):
        self.host_documents = host_documents
        self.sessions = sessions
        self.store = store
        self.transactions = transactions

    @_session_transaction
    def apply_graph_patch(
        self,
        session_id: str,
        operations: list[dict],
        expected_revision: int | None = None,
    ) -> SessionRecord:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "apply_graph_patch",
            "session_id": self.host_documents._host_session_id(session_id),
            "operations": operations,
        }
        payload["expected_revision"] = (
            record.graph_revision if expected_revision is None else expected_revision
        )
        self.host_documents._host_command(payload)
        self.host_documents._refresh_document_from_host(record)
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
        target_path: list[str | int],
        control_kind: str | None,
        value: Any | None,
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "create_value_control_for_socket",
            "session_id": self.host_documents._host_session_id(session_id),
            "target_node_id": target_node_id,
            "target_pin_id": target_pin_id,
            "target_path": target_path,
        }
        if control_kind:
            payload["control_kind"] = control_kind
        if value is not None:
            payload["value"] = value
        command = self.host_documents._host_command(payload)
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def create_socket_sink(
        self,
        session_id: str,
        source_node_id: str,
        source_pin_id: str,
        source_path: list[str | int],
        sink_kind: str,
        path: str | None,
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "create_sink_for_socket",
            "session_id": self.host_documents._host_session_id(session_id),
            "source_node_id": source_node_id,
            "source_pin_id": source_pin_id,
            "source_path": source_path,
            "sink_kind": sink_kind,
        }
        if path:
            payload["path"] = path
        command = self.host_documents._host_command(payload)
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def create_node_from_template(
        self, session_id: str, template_id: str, position_x: float, position_y: float, template_reference: dict | None = None
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "create_node_from_template",
            "session_id": self.host_documents._host_session_id(session_id),
            **({"template": object_copy(template_reference)} if template_reference is not None else {"template_id": template_id}),
            "position_x": position_x,
            "position_y": position_y,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def update_plugin_reference(self, session_id: str, node_id: str,
                                template_id: str, expected_revision: int, template_reference: dict | None = None) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "update_node_plugin_reference", "session_id": self.host_documents._host_session_id(session_id),
            "node_id": node_id, **({"template": object_copy(template_reference)} if template_reference is not None else {"template_id": template_id}), "expected_revision": expected_revision,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def set_graph_execution_model(
        self,
        session_id: str,
        execution_model: str,
        expected_revision: int | None = None,
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        payload: dict[str, Any] = {
            "command": "set_graph_execution_model",
            "session_id": self.host_documents._host_session_id(session_id),
            "execution_model": execution_model,
        }
        if expected_revision is not None:
            payload["expected_revision"] = expected_revision
        self.host_documents._host_command(payload)
        self.host_documents._refresh_document_from_host(record)
        record.lifecycle = "idle"
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        self.store.save_session(record)
        return self.sessions.get_blueprint_document(session_id)


    @_session_transaction
    def create_flow_node(
        self, session_id: str, kind: str, position_x: float, position_y: float
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "create_flow_node",
            "session_id": self.host_documents._host_session_id(session_id),
            "kind": kind,
            "position_x": position_x,
            "position_y": position_y,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def connect_exec_sockets(self, session_id: str, connection: dict[str, Any]) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "connect_exec_sockets",
            "session_id": self.host_documents._host_session_id(session_id),
            **connection,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def connect_blueprint_sockets(self, session_id: str, connection: dict[str, Any]) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "connect_blueprint_sockets",
            "session_id": self.host_documents._host_session_id(session_id),
            **connection,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def connect_compatible_fields(
        self, session_id: str, source_node_id: str, target_node_id: str,
        expected_revision: int | None = None, selected_connections: list[dict] | None = None
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "connect_compatible_fields",
            "session_id": self.host_documents._host_session_id(session_id),
            "source_node_id": source_node_id,
            "target_node_id": target_node_id,
            "expected_revision": record.graph_revision if expected_revision is None else expected_revision,
            "selected_connections": selected_connections or [],
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def update_node_field_value(
        self, session_id: str, node_id: str, pin_id: str, path: list[str | int], value: Any
    ) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "update_node_field_value",
            "session_id": self.host_documents._host_session_id(session_id),
            "node_id": node_id,
            "pin_id": pin_id,
            "path": path,
            "value": value,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def remove_blueprint_connection(self, session_id: str, edge_id: str) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._reject_graph_edit_if_active(record)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        command = self.host_documents._host_command({
            "command": "remove_blueprint_connection",
            "session_id": self.host_documents._host_session_id(session_id),
            "edge_id": edge_id,
        })
        return self.host_documents._save_graph_mutation(record, command)


    @_session_transaction
    def validate_graph(self, session_id: str) -> dict:
        record = self.store.get_session(session_id)
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        result = self.host_documents._host_command(
            {"command": "validate_graph", "session_id": self.host_documents._host_session_id(session_id)}
        )
        return {"ok": True, **result}


