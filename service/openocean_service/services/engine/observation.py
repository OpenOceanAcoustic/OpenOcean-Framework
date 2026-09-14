from __future__ import annotations

from pathlib import Path
import hashlib
import json
import re
from typing import Any

from openocean_service.adapters.app_host import AppHostError
from openocean_service.models.structured import object_copy, parse_json



class ObservationService:
    def __init__(self, *, config, events, host_documents, store):
        self.config = config
        self.events = events
        self.host_documents = host_documents
        self.store = store

    def resource_status(self) -> dict:
        result = self.host_documents._host_command({"command": "resource_status"})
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


    def debug_command(self, debug_session_id: str, command: str,
                      payload: dict | None = None) -> dict:
        result = self.host_documents._host_command({"command": command,
                                     "debug_session_id": debug_session_id,
                                     **(payload or {})})
        return {"ok": True, "debug_session_id": debug_session_id,
                "debug": result.get("debug", result)}


    def events_since(self, run_id: str, sequence: int) -> dict:
        self.store.get_run(run_id)
        try:
            data = self.host_documents._host_command(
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
        data = self.host_documents._host_command({"command": "trace_summary", "run_id": run_id})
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
        data = self.host_documents._host_command(command)
        return {"ok": True, "run_id": run_id, **data}


    def read_snapshot(self, run_id: str) -> tuple[Path, dict]:
        run = self.store.get_run(run_id)
        path, text = self._read_run_file(run.snapshot_path, "snapshot")
        return path, object_copy(parse_json(text))


    def read_preview(self, run_id: str, output_id: str) -> tuple[Path, dict]:
        run = self.store.get_run(run_id)
        if not run.snapshot_path:
            raise FileNotFoundError("run has no published snapshot")
        snapshot_path = Path(run.snapshot_path).resolve()
        snapshot_path.relative_to(self.config.workspace_root.resolve())
        with snapshot_path.open("rb") as stream:
            snapshot_bytes = stream.read(16 * 1024 * 1024 + 1)
        if len(snapshot_bytes) > 16 * 1024 * 1024:
            raise ValueError("snapshot exceeds preview discovery byte limit")
        snapshot = parse_json(snapshot_bytes.decode("utf-8"))
        if not isinstance(snapshot, dict) or not isinstance(snapshot.get("metadata"), dict):
            raise ValueError("snapshot metadata is invalid")
        if snapshot["metadata"].get("run_id") != run_id:
            raise ValueError("snapshot identity does not match the selected run")
        outputs = snapshot.get("outputs", [])
        if not isinstance(outputs, list) or not all(isinstance(item, dict) for item in outputs):
            raise ValueError("snapshot outputs are invalid")
        matches = [item for item in outputs if item.get("id") == output_id]
        if len(matches) != 1:
            raise ValueError("preview output is absent or ambiguous in the run snapshot")
        output = matches[0]
        uri = output.get("artifact_uri", "")
        matched = re.fullmatch(r"openocean-preview://sha256/([0-9a-f]{64})", uri) if isinstance(uri, str) else None
        if not matched or output.get("content_type") != "application/vnd.openocean.scalar-grid+json":
            raise ValueError("output does not declare a supported persisted preview")
        root = snapshot_path.parent / (snapshot_path.name + ".previews")
        # Derive the path from a snapshot-owned digest, never accept a client/plugin path.
        path = (root / (matched.group(1) + ".json")).resolve()
        path.relative_to(root.resolve())
        path.relative_to(self.config.workspace_root.resolve())
        with path.open("rb") as stream:
            raw = stream.read(8 * 1024 * 1024 + 1)
        if len(raw) > 8 * 1024 * 1024 or len(raw) != output.get("size_bytes"):
            raise ValueError("preview byte count does not match the snapshot")
        if hashlib.sha256(raw).hexdigest() != matched.group(1):
            raise ValueError("preview digest does not match the snapshot")
        payload = parse_json(raw.decode("utf-8"))
        if not isinstance(payload, dict) or payload.get("format") != "openocean.scalar-grid.v1":
            raise ValueError("preview format is invalid")
        return path, object_copy(payload)


    def read_report(self, run_id: str) -> tuple[Path, str]:
        run = self.store.get_run(run_id)
        return self._read_run_file(run.report_path, "report")


    def _read_run_file(self, path_text: str, label: str) -> tuple[Path, str]:
        if not path_text:
            raise FileNotFoundError(f"{label} path is empty")
        path = Path(path_text).resolve()
        path.relative_to(self.config.workspace_root)
        if not path.is_file():
            raise FileNotFoundError(f"{label} file not found: {path}")
        with path.open("rb") as stream:
            data = stream.read(16 * 1024 * 1024 + 1)
        if len(data) > 16 * 1024 * 1024:
            raise ValueError(f"{label} exceeds the file byte budget")
        return path, data.decode("utf-8")


