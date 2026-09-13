from __future__ import annotations

from pathlib import Path
from typing import Any

from openocean_service.adapters.app_host import AppHostError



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


    def read_snapshot(self, run_id: str) -> tuple[Path, str]:
        run = self.store.get_run(run_id)
        return self._read_run_file(run.snapshot_path, "snapshot")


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
        return path, path.read_text(encoding="utf-8", errors="replace")


