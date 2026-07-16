from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from threading import Lock
from time import time
from uuid import uuid4

from openocean_service.config import ServiceConfig


def _safe_id(value: str, *, field: str) -> str:
    if not value:
        raise ValueError(f"{field} is required")
    if len(value) > 96:
        raise ValueError(f"{field} is too long")
    allowed = set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
    if any(ch not in allowed for ch in value):
        raise ValueError(f"{field} contains unsupported characters")
    return value


@dataclass
class SessionRecord:
    session_id: str
    graph_json: str = "{}"
    blueprint_document_json: str = "{}"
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

    def to_json(self) -> dict:
        return {
            "session_id": self.session_id,
            "graph_json": self.graph_json,
            "blueprint_document_json": self.blueprint_document_json,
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
        return cls(
            session_id=data["session_id"],
            graph_json=data.get("graph_json", "{}"),
            blueprint_document_json=data.get("blueprint_document_json", "{}"),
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

    def to_json(self) -> dict:
        return {
            "run_id": self.run_id,
            "session_id": self.session_id,
            "lifecycle": self.lifecycle,
            "result": self.result,
            "status": self.status,
            "snapshot_path": self.snapshot_path,
            "report_path": self.report_path,
            "created_unix": self.created_unix,
            "updated_unix": self.updated_unix,
        }

    @classmethod
    def from_json(cls, data: dict) -> "RunRecord":
        return cls(
            run_id=data["run_id"],
            session_id=data["session_id"],
            lifecycle=data.get("lifecycle", "queued"),
            result=data.get("result"),
            status=data.get("status"),
            snapshot_path=data.get("snapshot_path", ""),
            report_path=data.get("report_path", ""),
            created_unix=float(data.get("created_unix", 0.0)),
            updated_unix=float(data.get("updated_unix", 0.0)),
        )


class FileBackedStateStore:
    def __init__(self, config: ServiceConfig) -> None:
        self.config = config
        self._lock = Lock()
        self.config.sessions_root.mkdir(parents=True, exist_ok=True)
        self.config.runs_root.mkdir(parents=True, exist_ok=True)

    def create_session(self, session_id: str | None = None) -> SessionRecord:
        session_id = _safe_id(session_id or f"session-{uuid4().hex}", field="session_id")
        with self._lock:
            path = self._session_path(session_id)
            if path.exists():
                raise ValueError("session already exists")
            now = time()
            record = SessionRecord(session_id=session_id, created_unix=now, updated_unix=now)
            self._write_json(path, record.to_json())
            return record

    def list_sessions(self) -> list[SessionRecord]:
        with self._lock:
            return [
                SessionRecord.from_json(self._read_json(path))
                for path in sorted(self.config.sessions_root.glob("*.json"))
            ]

    def get_session(self, session_id: str) -> SessionRecord:
        session_id = _safe_id(session_id, field="session_id")
        with self._lock:
            path = self._session_path(session_id)
            if not path.exists():
                raise KeyError("session not found")
            return SessionRecord.from_json(self._read_json(path))

    def save_session(self, record: SessionRecord) -> SessionRecord:
        record.session_id = _safe_id(record.session_id, field="session_id")
        record.updated_unix = time()
        with self._lock:
            self._write_json(self._session_path(record.session_id), record.to_json())
        return record

    def delete_session(self, session_id: str) -> None:
        session_id = _safe_id(session_id, field="session_id")
        with self._lock:
            path = self._session_path(session_id)
            if not path.exists():
                raise KeyError("session not found")
            path.unlink()

    def create_run(self, run_id: str | None, session_id: str) -> RunRecord:
        run_id = _safe_id(run_id or f"run-{uuid4().hex}", field="run_id")
        session_id = _safe_id(session_id, field="session_id")
        with self._lock:
            path = self._run_path(run_id)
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
            self._write_json(path, record.to_json())
            return record

    def get_run(self, run_id: str) -> RunRecord:
        run_id = _safe_id(run_id, field="run_id")
        with self._lock:
            path = self._run_path(run_id)
            if not path.exists():
                raise KeyError("run not found")
            return RunRecord.from_json(self._read_json(path))

    def list_runs(self, lifecycle: str | None = None) -> list[RunRecord]:
        with self._lock:
            records = [
                RunRecord.from_json(self._read_json(path))
                for path in sorted(self.config.runs_root.glob("*.json"))
            ]
        if lifecycle:
            records = [record for record in records if record.lifecycle == lifecycle]
        return records

    def save_run(self, record: RunRecord, *, touch: bool = True) -> RunRecord:
        record.run_id = _safe_id(record.run_id, field="run_id")
        if touch:
            record.updated_unix = time()
        with self._lock:
            self._write_json(self._run_path(record.run_id), record.to_json())
        return record

    def delete_run_record(self, run_id: str) -> None:
        run_id = _safe_id(run_id, field="run_id")
        with self._lock:
            path = self._run_path(run_id)
            if not path.exists():
                raise KeyError("run not found")
            path.unlink()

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

    @staticmethod
    def _read_json(path: Path) -> dict:
        return json.loads(path.read_text(encoding="utf-8"))

    @staticmethod
    def _write_json(path: Path, data: dict) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        temp = path.with_suffix(path.suffix + ".tmp")
        temp.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
        temp.replace(path)
