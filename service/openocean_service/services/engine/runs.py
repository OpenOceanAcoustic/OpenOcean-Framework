from __future__ import annotations

from contextlib import contextmanager
from threading import Lock
from time import time
from uuid import uuid4
from openocean_service.models.run_observation import (BUSINESS_STATES, TERMINAL_STATES,
    ConnectionState, ReconciliationState)
from weakref import WeakValueDictionary

from openocean_service.adapters.app_host import AppHostError
from openocean_service.state.memory_store import RunRecord

from .transactions import run_transaction as _run_transaction
from .transactions import session_transaction as _session_transaction


class RunsService:
    def __init__(self, *, config, events, host_documents, logger, store, transactions):
        self.config = config
        self.events = events
        self.host_documents = host_documents
        self.logger = logger
        self.store = store
        self.transactions = transactions
        self._observation_guard = Lock()
        self._observations = WeakValueDictionary()

    @_session_transaction
    def start_run(
        self, session_id: str, run_id: str | None, workflow_name: str,
        write_report: bool, write_trace: bool = False,
        external_event_mode: str = "disabled",
        external_event_log: str = "", checkpoint: str = "",
    ) -> RunRecord:
        record = self.store.get_session(session_id)
        if record.active_run_id or self.store.history_index.blocking_run(session_id):
            raise ValueError("session already has an active run or an unresolved historical run")
        self.host_documents._ensure_host_session(record)
        run = self.store.create_run(run_id, session_id)
        with self._pending_submission(run):
            snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
            report_rel = f"service_state/runs/{run.run_id}/report.html"
            run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
            run_root.mkdir(parents=True, exist_ok=True)
            run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
            run.report_path = str(self.config.workspace_root / report_rel) if write_report else ""
            self.host_documents._sync_graph_or_sample_to_host(record)
            command = {
                "command": "start_run",
                "id": run.request_id,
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
        if record.active_run_id or self.store.history_index.blocking_run(session_id):
            raise ValueError("session already has an active run or an unresolved historical run")
        self.host_documents._ensure_host_session(record)
        self.host_documents._sync_graph_or_sample_to_host(record)
        run = self.store.create_run(request.get("run_id"), session_id)
        with self._pending_submission(run):
            snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
            run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
            run_root.mkdir(parents=True, exist_ok=True)
            command = {
                "command": "start_debug_run",
                "id": run.request_id,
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


    @_run_transaction
    def request_pause(self, run_id: str, reason: str) -> RunRecord:
        run = self.store.get_run(run_id)
        self.host_documents._host_command({"command": "request_pause", "run_id": run_id, "reason": reason})
        self.events.push(run_id, "service.run.pause_requested", reason)
        return self._sync_run_status(run)


    @_run_transaction
    def request_cancel(self, run_id: str) -> RunRecord:
        run = self.store.get_run(run_id)
        self.host_documents._host_command({"command": "request_cancel", "run_id": run_id})
        self.events.push(run_id, "service.run.cancel_requested", "cancel requested")
        # Acceptance is not a terminal acknowledgement. Only the host can publish
        # cancelled after the execution and owned-resource cleanup have finished.
        return self._sync_run_status(run)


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


    @_run_transaction
    def resume_run(self, run_id: str, new_run_id: str | None, workflow_name: str, write_report: bool) -> RunRecord:
        paused = self._sync_run_status(self.store.get_run(run_id))
        if paused.lifecycle != "paused" or paused.needs_reconciliation:
            raise ValueError("resume requires a paused run")
        if not paused.snapshot_path:
            raise ValueError("resume requires paused run snapshot_path")
        session = self.store.get_session(paused.session_id)
        if (session.active_run_id not in {"", paused.run_id} or
                self.store.history_index.blocking_run(paused.session_id, excluding=paused.run_id)):
            raise ValueError("session already has another active run")
        run = self.store.create_run(new_run_id, paused.session_id)
        with self._pending_submission(run):
            snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
            report_rel = f"service_state/runs/{run.run_id}/report.html"
            run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
            run_root.mkdir(parents=True, exist_ok=True)
            run.snapshot_path = str(self.config.workspace_root / snapshot_rel)
            run.report_path = str(self.config.workspace_root / report_rel) if write_report else ""
            self.host_documents._host_command(
                {
                    "command": "resume_run",
                    "id": run.request_id,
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


    @contextmanager
    def _pending_submission(self, run: RunRecord):
        """Own failure publication only until the host accepts this new run.

        Callers hold the session transaction and bind the session after leaving
        this scope. Events/logging and accepted-run persistence stay outside: an
        observation failure must not turn an accepted backend run into failure.
        """
        run.request_id = uuid4().hex
        self.store.save_run(run)
        try:
            yield
        except Exception as exc:
            uncertain = isinstance(exc, AppHostError) and (
                exc.status.get("code") in {"AppHostError", "DeadlineExceeded", "ProcessFailed", "IoError", "JsonSyntax", "FailedPrecondition"}
                and str(exc.status.get("field_path", "")).startswith("app_host"))
            run.lifecycle = "reconciling" if uncertain else "failed"
            run.confirmed_lifecycle = None if uncertain else "failed"
            run.connection_state = ConnectionState.UNAVAILABLE if uncertain else ConnectionState.HEALTHY
            run.reconciliation_state = ReconciliationState.REQUIRED if uncertain else ReconciliationState.NONE
            if isinstance(exc, AppHostError):
                run.request_id = str(exc.status.get("request_id") or run.request_id)
                run.host_generation = exc.status.get("host_generation", run.host_generation)
            run.status = dict(exc.status) if isinstance(exc, AppHostError) else {
                "code": "RunSubmissionFailed",
                "message": str(exc),
                "field_path": "run_id",
            }
            # A lost submission response may follow external side effects.
            # Preserve that uncertainty; never replay the command here.
            if uncertain:
                run.status["reconciliation_required"] = True
                run.observation_error = dict(run.status)
            try:
                self.store.save_run(run)
                if uncertain:
                    session = self.store.get_session(run.session_id)
                    session.active_run_id = run.run_id
                    session.lifecycle = "reconciling"
                    self.store.save_session(session)
            except Exception as persistence_error:
                exc.add_note(f"Failed to persist run submission failure: {persistence_error}")
            raise


    def reconcile_run(self, run_id: str) -> RunRecord:
        return self._sync_run_status(self.store.get_run(run_id), force=True)

    def _sync_run_status(self, run: RunRecord, *, force: bool = False) -> RunRecord:
        if run.lifecycle in TERMINAL_STATES and not run.needs_reconciliation:
            return run
        if not force and run.needs_reconciliation and (
            run.reconciliation_state == ReconciliationState.MANUAL_REQUIRED or
            time() < run.next_reconciliation_unix):
            return run
        # Coalesce overlapping observations. Control requests never wait for this
        # lane: a caller already holding the session lock receives the last
        # published snapshot while another observer is awaiting that lock.
        with self._observation_guard:
            observation = self._observations.get(run.run_id)
            if observation is None:
                observation = Lock()
                self._observations[run.run_id] = observation
            acquired = observation.acquire(blocking=False)
        if not acquired:
            return self.store.get_run(run.run_id)
        try:
            data, failure = None, None
            try:
                data = self.host_documents._host_command({"command": "run_status", "run_id": run.run_id})
            except AppHostError as exc:
                failure = exc
            receipt = None
            if failure is not None and run.request_id and (force or run.needs_reconciliation):
                try:
                    candidate = self.host_documents._host_command({"command": "command_receipt", "request_id": run.request_id})
                    if (candidate.get("request_id") == run.request_id and candidate.get("run_id") == run.run_id
                            and candidate.get("command") in {"start_run", "start_debug_run", "resume_run"}
                            and candidate.get("format") == "openocean.command_receipt.v1"):
                        receipt = candidate
                except AppHostError:
                    pass  # Original observation failure and bounded retry remain authoritative.
            with self.transactions.acquire(run.session_id):
                current = self.store.get_run(run.run_id)
                if receipt is not None:
                    current.command_receipt = dict(receipt)
                    # Acceptance/completion of the submission command is not a
                    # computation terminal state. Only a pre-execution rejection
                    # proves that this request could not have started the run.
                    if receipt.get("state") == "rejected":
                        current.lifecycle = "failed"
                        current.confirmed_lifecycle = "failed"
                        current.connection_state = ConnectionState.HEALTHY
                        current.reconciliation_state = ReconciliationState.RESOLVED
                        current.observation_error = None
                        current.status = {"code": "RequestRejected", "message": "Host durably rejected submission before execution",
                                          "request_id": run.request_id}
                        self.store.save_run(current)
                        self._sync_session_after_run(current)
                        return current
                return self._sync_run_status_locked(current, data, failure, force=force)
        finally:
            observation.release()

    def _sync_run_status_locked(self, run: RunRecord, data: dict | None, failure: AppHostError | None, *, force: bool = False) -> RunRecord:
        if run.lifecycle in TERMINAL_STATES and not run.needs_reconciliation:
            return run
        if failure is not None:
            run.connection_state = ConnectionState.UNAVAILABLE
            run.observation_error = dict(failure.status)
            run.reconciliation_attempts = 1 if force else run.reconciliation_attempts + 1
            run.reconciliation_state = (ReconciliationState.MANUAL_REQUIRED
                if run.reconciliation_attempts >= 5 else ReconciliationState.REQUIRED)
            run.next_reconciliation_unix = time() + min(30, 2 ** min(run.reconciliation_attempts - 1, 5))
            # An observation is not an execution fact. Preserve confirmed state,
            # ownership and the ability to discover durable results after recovery.
            self.store.save_run(run, touch=False)
            self._retain_uncertain_session(run)
            return run
        if data is None:
            return run
        before = run.to_json()
        result = data.get("result", {})
        if not isinstance(result, dict):
            return run
        lifecycle = result.get("lifecycle", run.lifecycle)
        if "lifecycle" not in result or lifecycle not in BUSINESS_STATES or result.get("run_id", run.run_id) != run.run_id:
            return self._sync_run_status_locked(run, None, AppHostError("Invalid run observation", status={
                "code": "FailedPrecondition", "field_path": "app_host.run_status",
                "message": "Run observation has an invalid identity or lifecycle"}), force=force)
        run.lifecycle = lifecycle
        run.confirmed_lifecycle = lifecycle
        run.connection_state = ConnectionState.HEALTHY
        run.reconciliation_state = ReconciliationState.RESOLVED if run.needs_reconciliation else run.reconciliation_state
        run.reconciliation_attempts = 0
        run.next_reconciliation_unix = 0
        run.observation_error = None
        if (run.status or {}).get("reconciliation_required"):
            run.status = None
        run.result = {"result": result, "run_ok": data.get("run_ok", False)}
        if result.get("snapshot_path"):
            run.snapshot_path = result["snapshot_path"]
        if result.get("report_path"):
            run.report_path = result["report_path"]
        if run.to_json() != before:
            self.store.save_run(run)
        self._sync_session_after_run(run)
        return run


    def _retain_uncertain_session(self, run: RunRecord) -> None:
        try:
            session = self.store.get_session(run.session_id)
        except KeyError:
            return
        if not session.active_run_id:
            session.active_run_id = run.run_id
            session.lifecycle = "reconciling"
            self.store.save_session(session)

    def _sync_session_after_run(self, run: RunRecord) -> None:
        with self.transactions.acquire(run.session_id):
            try:
                session = self.store.get_session(run.session_id)
            except KeyError:
                return
            terminal = {"completed", "completed_with_recovery", "failed", "cancelled"}
            if not run.needs_reconciliation and run.lifecycle in terminal and session.active_run_id == run.run_id:
                session.active_run_id = ""
                session.lifecycle = "idle" if run.lifecycle == "completed" else run.lifecycle
                self.store.save_session(session)
                return
            if run.lifecycle in {"running", "pausing", "paused"} and session.active_run_id in {"", run.run_id} and (session.lifecycle != run.lifecycle or session.active_run_id != run.run_id):
                session.lifecycle = run.lifecycle
                session.active_run_id = run.run_id
                self.store.save_session(session)


