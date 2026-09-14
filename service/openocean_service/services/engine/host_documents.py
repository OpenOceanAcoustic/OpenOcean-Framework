from __future__ import annotations

from threading import Lock

from openocean_service.adapters.app_host import AppHostError
from openocean_service.state.memory_store import SessionRecord

from openocean_service.models.structured import object_copy


class HostDocumentsService:
    def __init__(self, *, adapter, store):
        self.adapter = adapter
        self.store = store
        self._capability_lock = Lock()
        self._capabilities_checked = False

    def _raw_command(self, payload: dict) -> dict:
        command = getattr(self.adapter, "command", None)
        if command is not None:
            return object_copy(command(object_copy(payload)))
        result = self.adapter.scenario([object_copy(payload)], name=payload.get("command", "command")).result
        return object_copy(result["commands"][0])

    def _host_command(self, payload: dict) -> dict:
        # Negotiate using a read-only command before any new-format mutation.
        with self._capability_lock:
            if not self._capabilities_checked:
                probe = self._raw_command({"command": "probe"})
                required = {"structured_documents.v1", "field_path_segments.v1"}
                if not required.issubset(set(probe.get("capabilities", []))):
                    raise ValueError("AppHost does not support structured document/path capabilities")
                self._capabilities_checked = True
        command = object_copy(payload)
        command["required_capabilities"] = ["structured_documents.v1", "field_path_segments.v1"]
        return self._raw_command(command)


    @staticmethod
    def _host_session_id(session_id: str) -> str:
        return f"host.{session_id}"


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
        document = object_copy(record.blueprint_document)
        if isinstance(document, dict) and document.get("format") == "openocean.blueprint_document":
            self._host_command(
                {
                    "command": "set_blueprint_document_json",
                    "session_id": self._host_session_id(record.session_id),
                    "blueprint_document": object_copy(record.blueprint_document),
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
                "graph": object_copy(record.graph),
            }
        )


    def _refresh_document_from_host(self, record: SessionRecord) -> None:
        exported = self._host_command(
            {
                "command": "export_blueprint_document_json",
                "session_id": self._host_session_id(record.session_id),
            }
        )
        document = object_copy(exported.get("blueprint_document"))
        if document.get("format") != "openocean.blueprint_document":
            raise ValueError("app_host returned an invalid Blueprint document")
        graph = document.get("graph")
        if not isinstance(graph, dict):
            raise ValueError("Blueprint document graph must be an object")
        record.blueprint_document = object_copy(document)
        record.graph = object_copy(graph)
        record.graph_revision = int(document.get("revision", 0))


    @staticmethod
    def _reject_graph_edit_if_active(record: SessionRecord) -> None:
        if record.active_run_id or record.lifecycle in {"running", "pausing", "paused"}:
            raise ValueError("session graph cannot be modified while a run is active")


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
            "connection_candidates": mutation.get("connection_candidates", []),
            "graph": object_copy(record.graph),
        }


