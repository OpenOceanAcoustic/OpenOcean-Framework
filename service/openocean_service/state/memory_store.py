from __future__ import annotations

import json
import os
import tempfile
from copy import deepcopy
from dataclasses import dataclass, field, fields
from pathlib import Path
from threading import Lock, RLock
from weakref import WeakValueDictionary
from time import time
from uuid import uuid4

from openocean_service.config import ServiceConfig
from .history_index import HistoryIndex
from openocean_service.models.run_observation import ConnectionState, ReconciliationState, UNRESOLVED
from openocean_service.models.structured import object_copy, legacy_object, parse_json


def _safe_id(value: str, *, field: str) -> str:
    if not value:
        raise ValueError(f"{field} is required")
    if len(value) > 96:
        raise ValueError(f"{field} is too long")
    allowed = set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
    if any(ch not in allowed for ch in value):
        raise ValueError(f"{field} contains unsupported characters")
    return value


@dataclass(init=False)
class SessionRecord:
    session_id: str
    _document: dict = field(default_factory=dict, repr=False)
    _legacy_graph: dict = field(default_factory=dict, repr=False)
    graph_revision: int = 0
    lifecycle: str = "idle"
    active_run_id: str = ""
    sample_plugin_id: str = ""
    sample_plugin_version: str = ""
    sample_node_id: str = ""
    project_id: str = ""
    project_root_locator: str = ""
    asset_id: str = ""
    bound_asset_revision: int = 0
    bound_asset_digest: str = ""
    created_unix: float = 0.0
    updated_unix: float = 0.0

    def __init__(self, session_id: str, graph: dict | None = None, blueprint_document: dict | None = None, **metadata):
        self.session_id = session_id
        for item in fields(type(self)):
            if item.name in {"session_id", "_document", "_legacy_graph"}:
                continue
            setattr(self, item.name, metadata.pop(item.name, item.default))
        if metadata:
            raise TypeError(f"Unknown session fields: {sorted(metadata)}")
        self._document = object_copy(blueprint_document or {})
        self._legacy_graph = object_copy(graph or {}) if not self._document else {}
        if self._document and not isinstance(self._document.get("graph"), dict):
            raise ValueError("BlueprintDocument requires a graph object")

    @property
    def blueprint_document(self) -> dict:
        return self._document

    @blueprint_document.setter
    def blueprint_document(self, document: dict) -> None:
        if not isinstance(document, dict) or document and not isinstance(document.get("graph"), dict):
            raise ValueError("BlueprintDocument requires a graph object")
        # Caller transfers its freshly decoded boundary object to this session.
        self._document = document
        self._legacy_graph = {}

    @property
    def graph(self) -> dict:
        return self._document["graph"] if self._document else self._legacy_graph

    def to_storage_json(self) -> dict:
        value = self.to_json(include_graph=False)
        value["state_version"] = 3
        if not self._document:
            value["legacy_graph"] = object_copy(self._legacy_graph)
        return value

    def to_json(self, *, include_graph: bool = True) -> dict:
        return {
            **({"graph": object_copy(self.graph)} if include_graph else {}),
            "session_id": self.session_id,
            "state_version": 2,
            "blueprint_document": object_copy(self.blueprint_document),
            "graph_revision": self.graph_revision,
            "lifecycle": self.lifecycle,
            "active_run_id": self.active_run_id,
            "sample_plugin_id": self.sample_plugin_id,
            "sample_plugin_version": self.sample_plugin_version,
            "sample_node_id": self.sample_node_id,
            "project_id": self.project_id,
            "project_root_locator": self.project_root_locator,
            "asset_id": self.asset_id,
            "bound_asset_revision": self.bound_asset_revision,
            "bound_asset_digest": self.bound_asset_digest,
            "created_unix": self.created_unix,
            "updated_unix": self.updated_unix,
        }

    @classmethod
    def from_json(cls, data: dict) -> "SessionRecord":
        version = data.get("state_version", 1)
        if type(version) is not int or version not in (1, 2, 3):
            raise ValueError("unsupported saved session state version")
        if version == 3 and any(key in data for key in ("graph", "graph_json", "blueprint_document_json")):
            raise ValueError("v3 session contains competing document representations")
        if version == 2 and ("graph_json" in data or "blueprint_document_json" in data):
            raise ValueError("v2 state cannot contain legacy document fields")
        if version == 1 and ("graph" in data or "blueprint_document" in data):
            raise ValueError("legacy state cannot contain dual document representations")
        if version >= 2 and data.get("graph") and data.get("blueprint_document"):
            if data["graph"] != data["blueprint_document"].get("graph"):
                raise ValueError("saved graph disagrees with BlueprintDocument; explicit migration required")
        return cls(
            session_id=data["session_id"],
            graph=(data.get("legacy_graph", {}) if version == 3 else data.get("graph", {})) if version >= 2 else legacy_object(data.get("graph_json", "{}")),
            blueprint_document=data.get("blueprint_document", {}) if version >= 2 else legacy_object(data.get("blueprint_document_json", "{}")),
            graph_revision=int(data.get("graph_revision", 0)),
            lifecycle=data.get("lifecycle", "idle"),
            active_run_id=data.get("active_run_id", ""),
            sample_plugin_id=data.get("sample_plugin_id", ""),
            sample_plugin_version=data.get("sample_plugin_version", ""),
            sample_node_id=data.get("sample_node_id", ""),
            project_id=data.get("project_id", ""),
            project_root_locator=data.get("project_root_locator", ""),
            asset_id=data.get("asset_id", ""),
            bound_asset_revision=int(data.get("bound_asset_revision", 0)),
            bound_asset_digest=data.get("bound_asset_digest", ""),
            created_unix=float(data.get("created_unix", 0.0)),
            updated_unix=float(data.get("updated_unix", 0.0)),
        )


@dataclass
class RunRecord:
    run_id: str
    session_id: str
    lifecycle: str = "queued"
    result: dict | None = None
    status: dict | None = None
    snapshot_path: str = ""
    report_path: str = ""
    created_unix: float = 0.0
    updated_unix: float = 0.0
    confirmed_lifecycle: str | None = None
    connection_state: ConnectionState = ConnectionState.HEALTHY
    reconciliation_state: ReconciliationState = ReconciliationState.NONE
    reconciliation_attempts: int = 0
    next_reconciliation_unix: float = 0.0
    observation_error: dict | None = None
    request_id: str = ""
    host_generation: int | None = None
    command_receipt: dict | None = None

    @property
    def needs_reconciliation(self) -> bool:
        return self.reconciliation_state in UNRESOLVED

    def to_storage_json(self) -> dict:
        # Old consumers require top-level run_id and reject this version instead
        # of silently rewriting records without uncertainty ownership.
        return {"format": "openocean.service_run.v2", "run": self.to_json()}

    def to_json(self) -> dict:
        return {
            "run_id": self.run_id,
            "session_id": self.session_id,
            "lifecycle": self.lifecycle,
            "result": deepcopy(self.result),
            "status": deepcopy(self.status),
            "snapshot_path": self.snapshot_path,
            "report_path": self.report_path,
            "created_unix": self.created_unix,
            "updated_unix": self.updated_unix,
            "confirmed_lifecycle": self.confirmed_lifecycle,
            "connection_state": self.connection_state.value,
            "reconciliation_state": self.reconciliation_state.value,
            "reconciliation_attempts": self.reconciliation_attempts,
            "next_reconciliation_unix": self.next_reconciliation_unix,
            "observation_error": deepcopy(self.observation_error),
            "request_id": self.request_id,
            "host_generation": self.host_generation,
            "command_receipt": deepcopy(self.command_receipt),
        }

    @classmethod
    def from_json(cls, data: dict) -> "RunRecord":
        if "format" in data:
            if data["format"] != "openocean.service_run.v2" or not isinstance(data.get("run"), dict):
                raise ValueError("Unsupported service run storage format")
            data = data["run"]
        legacy_uncertain = ("reconciliation_state" not in data and
                            (data.get("lifecycle") == "reconciling" or
                             bool((data.get("status") or {}).get("reconciliation_required"))))
        return cls(
            run_id=data["run_id"],
            session_id=data["session_id"],
            lifecycle="reconciling" if legacy_uncertain else data.get("lifecycle", "queued"),
            result=deepcopy(data.get("result")),
            status=deepcopy(data.get("status")),
            snapshot_path=data.get("snapshot_path", ""),
            report_path=data.get("report_path", ""),
            created_unix=float(data.get("created_unix", 0.0)),
            updated_unix=float(data.get("updated_unix", 0.0)),
            confirmed_lifecycle=data.get("confirmed_lifecycle") if legacy_uncertain else data.get("confirmed_lifecycle", data.get("lifecycle")),
            connection_state=ConnectionState(data.get("connection_state", "unavailable" if legacy_uncertain else "healthy")),
            reconciliation_state=ReconciliationState(data.get("reconciliation_state", "required" if legacy_uncertain else "none")),
            reconciliation_attempts=int(data.get("reconciliation_attempts", 0)),
            next_reconciliation_unix=float(data.get("next_reconciliation_unix", 0)),
            observation_error=deepcopy(data.get("observation_error", data.get("status") if legacy_uncertain else None)),
            request_id=data.get("request_id", ""), host_generation=data.get("host_generation"),
            command_receipt=deepcopy(data.get("command_receipt")),
        )


class FileBackedStateStore:
    def __init__(self, config: ServiceConfig) -> None:
        self.config = config
        self._lock = Lock()
        self._record_locks = WeakValueDictionary()
        self.config.sessions_root.mkdir(parents=True, exist_ok=True)
        self.config.runs_root.mkdir(parents=True, exist_ok=True)
        self.history_index = HistoryIndex(self.config.runs_root, lambda path: RunRecord.from_json(self._read_json(path)).to_json())

    def _record_lock(self, path: Path):
        with self._lock:
            lock = self._record_locks.get(path)
            if lock is None:
                lock = RLock()
                self._record_locks[path] = lock
            return lock

    def create_session(self, session_id: str | None = None) -> SessionRecord:
        session_id = _safe_id(session_id or f"session-{uuid4().hex}", field="session_id")
        path = self._session_path(session_id)
        with self._record_lock(path):
            if path.exists():
                raise ValueError("session already exists")
            now = time()
            record = SessionRecord(session_id=session_id, created_unix=now, updated_unix=now)
            self._write_json(path, record.to_storage_json())
            return record

    def list_sessions(self) -> list[SessionRecord]:
        return [self.get_session(path.stem) for path in sorted(self.config.sessions_root.glob("*.json"))]

    def get_session(self, session_id: str) -> SessionRecord:
        session_id = _safe_id(session_id, field="session_id")
        path = self._session_path(session_id)
        with self._record_lock(path):
            if not path.exists():
                raise KeyError("session not found")
            return self._read_session(path)

    def save_session(self, record: SessionRecord) -> SessionRecord:
        record.session_id = _safe_id(record.session_id, field="session_id")
        record.updated_unix = time()
        with self._record_lock(self._session_path(record.session_id)):
            self._write_json(self._session_path(record.session_id), record.to_storage_json())
        return record

    def delete_session(self, session_id: str) -> None:
        session_id = _safe_id(session_id, field="session_id")
        path = self._session_path(session_id)
        with self._record_lock(path):
            if not path.exists():
                raise KeyError("session not found")
            path.unlink()

    def create_run(self, run_id: str | None, session_id: str) -> RunRecord:
        run_id = _safe_id(run_id or f"run-{uuid4().hex}", field="run_id")
        session_id = _safe_id(session_id, field="session_id")
        path = self._run_path(run_id)
        with self._record_lock(path):
            if path.exists():
                raise ValueError("run already exists")
            now = time()
            record = RunRecord(
                run_id=run_id,
                session_id=session_id,
                lifecycle="running",
                created_unix=now,
                updated_unix=now,
            )
            self._write_run_record(path, record)
            self.history_index.update(path, record.to_json())
            return record

    def get_run(self, run_id: str) -> RunRecord:
        run_id = _safe_id(run_id, field="run_id")
        path = self._run_path(run_id)
        with self._record_lock(path):
            if not path.exists():
                raise KeyError("run not found")
            return RunRecord.from_json(self._read_json(path))

    def list_runs(self, lifecycle: str | None = None) -> list[RunRecord]:
        records = [self.get_run(path.stem) for path in sorted(self.config.runs_root.glob("*.json"))]
        if lifecycle:
            records = [record for record in records if record.lifecycle == lifecycle]
        return records

    def save_run(self, record: RunRecord, *, touch: bool = True) -> RunRecord:
        record.run_id = _safe_id(record.run_id, field="run_id")
        if touch:
            record.updated_unix = time()
        with self._record_lock(self._run_path(record.run_id)):
            self._write_run_record(self._run_path(record.run_id), record)
            self.history_index.update(self._run_path(record.run_id), record.to_json())
        return record

    def delete_run_record(self, run_id: str) -> None:
        run_id = _safe_id(run_id, field="run_id")
        path = self._run_path(run_id)
        with self._record_lock(path):
            if not path.exists():
                raise KeyError("run not found")
            path.unlink()
            self.history_index.remove(run_id)

    def run_record_path(self, run_id: str) -> Path:
        run_id = _safe_id(run_id, field="run_id")
        return self._run_path(run_id)

    def run_artifact_root(self, run_id: str) -> Path:
        run_id = _safe_id(run_id, field="run_id")
        return self.config.runs_root / run_id

    def _session_path(self, session_id: str) -> Path:
        return self.config.sessions_root / f"{session_id}.json"

    def _run_path(self, run_id: str) -> Path:
        return self.config.runs_root / f"{run_id}.json"

    def _read_session(self, path: Path) -> SessionRecord:
        data = self._read_json(path)
        record = SessionRecord.from_json(data)
        if data.get("state_version", 1) < 3:
            # Decode completely before atomic promotion. A failed migration leaves v1 intact.
            self._write_json(path, record.to_storage_json())
        return record

    def _write_run_record(self, path: Path, record: RunRecord) -> None:
        if path.exists():
            previous = self._read_json(path)
            if "format" not in previous:
                backup = path.parent / ".legacy-v1" / path.name
                backup.parent.mkdir(parents=True, exist_ok=True)
                if not backup.exists():
                    self._write_json(backup, previous)
        self._write_json(path, record.to_storage_json())

    @staticmethod
    def _read_json(path: Path) -> dict:
        with path.open("rb") as stream:
            raw = stream.read(16 * 1024 * 1024 + 1)
        value = parse_json(raw.decode("utf-8"))
        if not isinstance(value, dict):
            raise ValueError("saved state must be an object")
        return value

    @staticmethod
    def _write_json(path: Path, data: dict) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        encoded = json.dumps(data, ensure_ascii=False, allow_nan=False, indent=2)
        if len(encoded.encode("utf-8")) > 16 * 1024 * 1024:
            raise ValueError("saved state exceeds byte budget")
        descriptor, name = tempfile.mkstemp(prefix=path.name + ".", suffix=".tmp", dir=path.parent)
        try:
            with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
                stream.write(encoded)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(name, path)
            if os.name == "posix":
                directory = os.open(path.parent, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
                try:
                    os.fsync(directory)
                finally:
                    os.close(directory)
        finally:
            Path(name).unlink(missing_ok=True)
