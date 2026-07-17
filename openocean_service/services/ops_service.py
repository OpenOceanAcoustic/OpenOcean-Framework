from __future__ import annotations

import shutil
import sys
from dataclasses import dataclass
from pathlib import Path
from time import time

import fastapi

from openocean_service.config import ServiceConfig
from openocean_service.models.ops import CleanupItem
from openocean_service.services.engine_service import EngineService
from openocean_service.state.memory_store import FileBackedStateStore, RunRecord


@dataclass(frozen=True)
class CleanupCandidate:
    kind: str
    path: Path
    bytes: int
    reason: str

    def to_item(self) -> CleanupItem:
        return CleanupItem(
            kind=self.kind,
            path=str(self.path),
            bytes=self.bytes,
            reason=self.reason,
        )


class OpsService:
    def __init__(self, engine: EngineService) -> None:
        self.engine = engine
        self.config: ServiceConfig = engine.config
        self.store: FileBackedStateStore = engine.store

    def health(self) -> dict:
        checks = [
            self._check_app_host(),
            self._check_interactive_app_host(),
            self._check_workspace_writable(),
            self._check_service_state_rw(),
        ]
        ok = all(check["ok"] for check in checks)
        return {
            "ok": ok,
            "status": "ok" if ok else "degraded",
            "service": "openocean_fastapi_service",
            "python_version": sys.version.split()[0],
            "fastapi_version": fastapi.__version__,
            "product_version": self.config.product_version,
            "source_commit": self.config.source_commit,
            "build_type": self.config.build_type,
            "target_arch": self.config.target_arch,
            "checks": checks,
        }

    def config_summary(self) -> dict:
        return {
            "ok": True,
            "repo_root": str(self.config.repo_root),
            "workspace_root": str(self.config.workspace_root),
            "service_state_root": str(self.config.service_state_root),
            "app_host_path": str(self.config.app_host_path),
            "command_timeout_seconds": self.config.command_timeout_seconds,
            "max_stdout_bytes": self.config.max_stdout_bytes,
            "max_stderr_bytes": self.config.max_stderr_bytes,
            "log_path": str(self.config.service_log_path),
            "log_max_bytes": self.config.log_max_bytes,
            "log_backup_count": self.config.log_backup_count,
        }

    def state_summary(self) -> dict:
        return {
            "ok": True,
            "sessions": self._count_files(self.config.sessions_root, "*.json"),
            "runs": self._count_files(self.config.runs_root, "*.json"),
            "scenarios": self._count_files(self.config.scenarios_root, "*.json"),
            "results": self._count_files(self.config.results_root, "*.result.json"),
            "run_artifact_dirs": self._count_dirs(self.config.runs_root),
            "service_log_bytes": self._file_size(self.config.service_log_path),
        }

    def resource_status(self) -> dict:
        return self.engine.resource_status()

    def list_runs(self, lifecycle: str | None = None) -> dict:
        runs = [
            {
                "run_id": record.run_id,
                "session_id": record.session_id,
                "lifecycle": record.lifecycle,
                "snapshot_path": record.snapshot_path,
                "report_path": record.report_path,
                "created_unix": record.created_unix,
                "updated_unix": record.updated_unix,
            }
            for record in self.store.list_runs(lifecycle)
        ]
        return {"ok": True, "lifecycle": lifecycle, "runs": runs}

    def reconcile_stuck_runs(self, *, dry_run: bool, stuck_seconds: int) -> dict:
        now = time()
        candidates = [
            record
            for record in self.store.list_runs("running")
            if now - max(record.updated_unix, record.created_unix) >= stuck_seconds
        ]
        reconciled: list[str] = []
        if not dry_run:
            for record in candidates:
                record.lifecycle = "failed"
                record.status = {
                    "code": "ServiceRunReconciled",
                    "message": "running run exceeded stuck threshold",
                    "field_path": "run.lifecycle",
                    "suggestion": "Inspect service logs and rerun if needed.",
                }
                self.store.save_run(record)
                self._clear_active_session(record)
                reconciled.append(record.run_id)
        return {
            "ok": True,
            "dry_run": dry_run,
            "stuck_seconds": stuck_seconds,
            "candidates": [record.run_id for record in candidates],
            "reconciled": reconciled,
        }

    def cleanup_plan(
        self,
        *,
        scenario_retention_seconds: int,
        result_retention_seconds: int,
        run_retention_seconds: int,
    ) -> list[CleanupCandidate]:
        now = time()
        candidates: list[CleanupCandidate] = []
        candidates.extend(
            self._old_files(
                self.config.scenarios_root,
                "*.json",
                older_than=now - scenario_retention_seconds,
                kind="scenario",
                reason="scenario retention expired",
            )
        )
        candidates.extend(
            self._old_files(
                self.config.results_root,
                "*.result.json",
                older_than=now - result_retention_seconds,
                kind="result",
                reason="result retention expired",
            )
        )
        for record in self.store.list_runs():
            if record.lifecycle not in {"completed", "failed"}:
                continue
            updated = max(record.updated_unix, record.created_unix)
            if updated and now - updated < run_retention_seconds:
                continue
            record_path = self.store.run_record_path(record.run_id)
            artifact_root = self.store.run_artifact_root(record.run_id)
            if record_path.exists():
                candidates.append(
                    CleanupCandidate(
                        kind="run_record",
                        path=record_path,
                        bytes=self._file_size(record_path),
                        reason=f"{record.lifecycle} run retention expired",
                    )
                )
            if artifact_root.is_dir():
                candidates.append(
                    CleanupCandidate(
                        kind="run_artifact",
                        path=artifact_root,
                        bytes=self._path_size(artifact_root),
                        reason=f"{record.lifecycle} run artifact retention expired",
                    )
                )
        return candidates

    def cleanup_apply(self, candidates: list[CleanupCandidate]) -> dict:
        deleted: list[CleanupItem] = []
        failed: list[CleanupItem] = []
        skipped: list[CleanupItem] = []
        for candidate in candidates:
            item = candidate.to_item()
            try:
                self._assert_service_state_path(candidate.path)
                if not candidate.path.exists():
                    skipped.append(item)
                    continue
                if candidate.path.is_dir():
                    shutil.rmtree(candidate.path)
                else:
                    candidate.path.unlink()
                deleted.append(item)
            except Exception as exc:  # noqa: BLE001 - deletion boundary reports per-item failures.
                failed.append(
                    CleanupItem(
                        kind=candidate.kind,
                        path=str(candidate.path),
                        bytes=candidate.bytes,
                        reason=f"{candidate.reason}: {exc}",
                    )
                )
        return {"deleted": deleted, "failed": failed, "skipped": skipped}

    def cleanup_response(self, candidates: list[CleanupCandidate], *, dry_run: bool) -> dict:
        if dry_run:
            return {
                "ok": True,
                "dry_run": True,
                "candidates": [candidate.to_item() for candidate in candidates],
                "deleted": [],
                "failed": [],
                "skipped": [],
            }
        result = self.cleanup_apply(candidates)
        return {
            "ok": not result["failed"],
            "dry_run": False,
            "candidates": [candidate.to_item() for candidate in candidates],
            **result,
        }

    def recent_logs(self, *, limit: int) -> dict:
        limit = max(1, min(limit, 1000))
        path = self.config.service_log_path
        if not path.is_file():
            return {"ok": True, "log_path": str(path), "limit": limit, "lines": []}
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        return {"ok": True, "log_path": str(path), "limit": limit, "lines": lines[-limit:]}

    def _clear_active_session(self, record: RunRecord) -> None:
        try:
            session = self.store.get_session(record.session_id)
        except KeyError:
            return
        if session.active_run_id == record.run_id:
            session.active_run_id = ""
            session.lifecycle = "failed"
            self.store.save_session(session)

    def _check_app_host(self) -> dict:
        ok = self.config.app_host_path.is_file()
        return {
            "name": "app_host",
            "ok": ok,
            "message": str(self.config.app_host_path) if ok else "openocean_app_host does not exist",
        }

    def _check_interactive_app_host(self) -> dict:
        health_check = getattr(self.engine.adapter, "health_check", None)
        if health_check is None:
            return {"name": "interactive_app_host", "ok": True, "message": "not configured"}
        return health_check()

    def _check_workspace_writable(self) -> dict:
        return self._check_writable_dir(self.config.workspace_root, "workspace")

    def _check_service_state_rw(self) -> dict:
        return self._check_writable_dir(self.config.service_state_root, "service_state")

    def _check_writable_dir(self, path: Path, name: str) -> dict:
        try:
            path.mkdir(parents=True, exist_ok=True)
            probe = path / ".openocean_write_probe"
            probe.write_text("ok", encoding="utf-8")
            probe.unlink()
            return {"name": name, "ok": True, "message": str(path)}
        except Exception as exc:  # noqa: BLE001 - health check should report degradation.
            return {"name": name, "ok": False, "message": str(exc)}

    def _old_files(
        self,
        root: Path,
        pattern: str,
        *,
        older_than: float,
        kind: str,
        reason: str,
    ) -> list[CleanupCandidate]:
        if not root.exists():
            return []
        candidates: list[CleanupCandidate] = []
        for path in sorted(root.glob(pattern)):
            if not path.is_file():
                continue
            self._assert_service_state_path(path)
            if path.stat().st_mtime <= older_than:
                candidates.append(
                    CleanupCandidate(
                        kind=kind,
                        path=path,
                        bytes=self._file_size(path),
                        reason=reason,
                    )
                )
        return candidates

    def _assert_service_state_path(self, path: Path) -> None:
        resolved = path.resolve()
        root = self.config.service_state_root.resolve()
        resolved.relative_to(root)

    @staticmethod
    def _count_files(root: Path, pattern: str) -> int:
        if not root.exists():
            return 0
        return sum(1 for path in root.glob(pattern) if path.is_file())

    @staticmethod
    def _count_dirs(root: Path) -> int:
        if not root.exists():
            return 0
        return sum(1 for path in root.iterdir() if path.is_dir())

    @staticmethod
    def _file_size(path: Path) -> int:
        return path.stat().st_size if path.is_file() else 0

    @classmethod
    def _path_size(cls, path: Path) -> int:
        if path.is_file():
            return cls._file_size(path)
        if not path.is_dir():
            return 0
        return sum(cls._file_size(child) for child in path.rglob("*") if child.is_file())
