from __future__ import annotations

import json

from openocean_service.adapters.app_host import AppHostError
from openocean_service.state.memory_store import RunRecord, SessionRecord

from .transactions import session_transaction as _session_transaction


class RunsService:
    def __init__(self, *, adapter, config, events, host_documents, logger, store, transactions):
        self.adapter = adapter
        self.config = config
        self.events = events
        self.host_documents = host_documents
        self.logger = logger
        self.store = store
        self.transactions = transactions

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
        self.host_documents._ensure_host_session(record)
        run = self.store.create_run(run_id, session_id)
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        report_rel = f"service_state/runs/{run.run_id}/report.html"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
        run.report_path = str(self.config.workspace_root / report_rel) if write_report else ""
        self.host_documents._sync_graph_or_sample_to_host(record)
        try:
            command = {
                    "command": "start_run",
                    "session_id": self.host_documents._host_session_id(session_id),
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
            self.host_documents._host_command(command)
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
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        run = self.store.create_run(request.get("run_id"), session_id)
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        command = {
            "command": "start_debug_run",
            "session_id": self.host_documents._host_session_id(session_id),
            "run_id": run.run_id,
            "workflow_name": request.get("workflow_name", ""),
            "snapshot": snapshot_rel,
            "debug_session_id": request.get("debug_session_id", ""),
            "breakpoints": request.get("breakpoints", []),
            "watches": request.get("watches", []),
            "pause_timeout_ms": request.get("pause_timeout_ms", 1_800_000),
            "write_trace": request.get("write_trace", False),
        }

        result = self.host_documents._host_command(command)
        debug_id = result.get("debug_session_id") or f"debug.{run.run_id}"
        run.lifecycle = "running"
        run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
        self.store.save_run(run)
        record.lifecycle = "running"
        record.active_run_id = run.run_id
        self.store.save_session(record)
        return {"ok": True, "debug_session_id": debug_id,
                "debug": {"state": "running", "run_id": run.run_id}}


    def request_pause(self, run_id: str, reason: str) -> RunRecord:
        run = self.store.get_run(run_id)
        self.host_documents._host_command({"command": "request_pause", "run_id": run_id, "reason": reason})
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
        self.host_documents._host_command({"command": "request_cancel", "run_id": run_id})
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
        result = self.host_documents._host_command(
            {"command": "submit_external_event", "run_id": run_id, **event}
        )
        return {"ok": True, "run_id": run_id, **result}


    def close_external_event_input(self, run_id: str) -> dict:
        self.store.get_run(run_id)
        result = self.host_documents._host_command(
            {"command": "close_external_event_input", "run_id": run_id}
        )
        return {"ok": True, "run_id": run_id, **result}


    def simulation_status(self, run_id: str) -> dict:
        self.store.get_run(run_id)
        result = self.host_documents._host_command({"command": "simulation_status", "run_id": run_id})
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
        self.host_documents._host_command(
            {
                "command": "resume_run",
                "session_id": self.host_documents._host_session_id(paused.session_id),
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


    def _run_background(self, session: SessionRecord, run: RunRecord, workflow_name: str, write_report: bool) -> None:
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        report_rel = f"service_state/runs/{run.run_id}/report.html"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        commands = [
            {"command": "create_session", "session_id": self.host_documents._host_session_id(session.session_id)},
        ]
        try:
            persisted_document = json.loads(session.blueprint_document_json)
        except json.JSONDecodeError:
            persisted_document = {}
        if isinstance(persisted_document, dict) and persisted_document.get("format") == "openocean.blueprint_document":
            commands.append(
                {
                    "command": "set_blueprint_document_json",
                    "session_id": self.host_documents._host_session_id(session.session_id),
                    "blueprint_document_json": session.blueprint_document_json,
                }
            )
        elif session.sample_plugin_id:
            commands.append(
                {
                    "command": "load_installed_sample",
                    "session_id": self.host_documents._host_session_id(session.session_id),
                    "plugin_id": session.sample_plugin_id,
                    "plugin_version": session.sample_plugin_version,
                    "node_id": session.sample_node_id or "sample_node",
                }
            )
        else:
            commands.append(
                {
                    "command": "set_graph_json",
                    "session_id": self.host_documents._host_session_id(session.session_id),
                    "graph_json": session.graph_json,
                }
            )
        commands.extend([
            {
                "command": "run_blocking",
                "session_id": self.host_documents._host_session_id(session.session_id),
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


    def _sync_run_status(self, run: RunRecord) -> RunRecord:
        if run.lifecycle in {"completed", "completed_with_recovery", "failed", "cancelled"}:
            return run
        try:
            data = self.host_documents._host_command({"command": "run_status", "run_id": run.run_id})
        except AppHostError as exc:
            if (exc.status.get("code") == "FileNotFound"
                    or str(exc.status.get("field_path", "")).startswith("app_host")):
                run.lifecycle = "failed"
                run.status = {**exc.status, "reconciliation_required": True}
                self.store.save_run(run)
                self.events.push(run.run_id, "service.run.host_unavailable",
                                 "Host state was lost; external effects require reconciliation. No replay was attempted.")
                self._sync_session_after_run(run)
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
        with self.transactions.acquire(run.session_id):
            try:
                session = self.store.get_session(run.session_id)
            except KeyError:
                return
            terminal = {"completed", "completed_with_recovery", "failed", "cancelled"}
            if run.lifecycle in terminal and session.active_run_id == run.run_id:
                session.active_run_id = ""
                session.lifecycle = "idle" if run.lifecycle == "completed" else run.lifecycle
                self.store.save_session(session)
                return
            if run.lifecycle == "paused":
                session.lifecycle = "paused"
                session.active_run_id = run.run_id
                self.store.save_session(session)


