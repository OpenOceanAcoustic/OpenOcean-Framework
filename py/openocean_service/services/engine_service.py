from __future__ import annotations

import json
import logging
from pathlib import Path
from threading import Thread

from openocean_service.adapters.app_host import AppHostAdapter, AppHostError
from openocean_service.config import ServiceConfig
from openocean_service.services.path_guard import validate_apkg_path
from openocean_service.state.event_ring import EventRing
from openocean_service.state.memory_store import (
    FileBackedStateStore,
    RunRecord,
    SessionRecord,
)


def _json_text(value: dict | str) -> str:
    if isinstance(value, str):
        json.loads(value)
        return value
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def _json_value(text: str) -> dict | str:
    parsed = json.loads(text)
    return parsed if isinstance(parsed, dict) else text


class EngineService:
    def __init__(
        self,
        config: ServiceConfig,
        adapter: AppHostAdapter | None = None,
        store: FileBackedStateStore | None = None,
        events: EventRing | None = None,
        logger: logging.Logger | None = None,
    ) -> None:
        self.config = config
        self.logger = logger or logging.getLogger("openocean_service")
        self.adapter = adapter or AppHostAdapter(config, self.logger)
        self.store = store or FileBackedStateStore(config)
        self.events = events or EventRing()

    def health(self) -> dict:
        return {
            "ok": True,
            "service": "openocean_fastapi_service",
            "app_host_path": str(self.config.app_host_path),
            "workspace_root": str(self.config.workspace_root),
            "plugin_store_root": str(self.config.plugin_store_root),
        }

    def list_plugins(self) -> dict:
        result = self.adapter.probe()
        return {
            "ok": bool(result.get("ok", False)),
            "packages": result.get("packages", []),
            "package_count": int(result.get("package_count", 0)),
        }

    def install_plugin(self, apkg_path: str) -> dict:
        apkg = validate_apkg_path(apkg_path)
        result = self.adapter.scenario(
            [{"command": "install_plugin", "apkg": str(apkg)}],
            name="install_plugin",
        ).result
        command = result["commands"][0]
        return {
            "ok": True,
            "plugin_id": command.get("plugin_id", ""),
            "plugin_version": command.get("plugin_version", ""),
            "abi_version": command.get("abi_version", ""),
            "install_root": command.get("install_root", ""),
            "generation": command.get("generation", 0),
        }

    def create_session(self, session_id: str | None = None) -> SessionRecord:
        return self.store.create_session(session_id)

    def list_sessions(self) -> list[SessionRecord]:
        return self.store.list_sessions()

    def delete_session(self, session_id: str) -> None:
        self.store.delete_session(session_id)

    def set_graph(self, session_id: str, graph_json: dict | str) -> SessionRecord:
        record = self.store.get_session(session_id)
        text = _json_text(graph_json)
        commands = [
            {"command": "create_session", "session_id": self._host_session_id(session_id)},
            {"command": "set_graph_json", "session_id": self._host_session_id(session_id), "graph_json": text},
            {"command": "export_graph_json", "session_id": self._host_session_id(session_id)},
        ]
        result = self.adapter.scenario(commands, name="set_graph").result
        record.graph_json = result["commands"][2]["graph_json"]
        record.graph_revision += 1
        record.lifecycle = "idle"
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        return self.store.save_session(record)

    def get_graph(self, session_id: str) -> dict:
        record = self.store.get_session(session_id)
        return {
            "ok": True,
            "session_id": record.session_id,
            "graph_revision": record.graph_revision,
            "graph_json": _json_value(record.graph_json),
        }

    def apply_graph_patch(self, session_id: str, operations: list[dict]) -> SessionRecord:
        record = self.store.get_session(session_id)
        commands = [
            {"command": "create_session", "session_id": self._host_session_id(session_id)},
            {"command": "set_graph_json", "session_id": self._host_session_id(session_id), "graph_json": record.graph_json},
            {"command": "apply_graph_patch", "session_id": self._host_session_id(session_id), "operations": operations},
            {"command": "export_graph_json", "session_id": self._host_session_id(session_id)},
        ]
        result = self.adapter.scenario(commands, name="patch_graph").result
        record.graph_json = result["commands"][3]["graph_json"]
        record.graph_revision += 1
        record.sample_plugin_id = ""
        record.sample_plugin_version = ""
        record.sample_node_id = ""
        return self.store.save_session(record)

    def load_installed_sample(self, session_id: str, plugin_id: str, plugin_version: str, node_id: str) -> SessionRecord:
        record = self.store.get_session(session_id)
        commands = [
            {"command": "create_session", "session_id": self._host_session_id(session_id)},
            {
                "command": "load_installed_sample",
                "session_id": self._host_session_id(session_id),
                "plugin_id": plugin_id,
                "plugin_version": plugin_version,
                "node_id": node_id,
            },
            {"command": "export_graph_json", "session_id": self._host_session_id(session_id)},
        ]
        result = self.adapter.scenario(commands, name="load_sample").result
        record.graph_json = result["commands"][2]["graph_json"]
        record.graph_revision += 1
        record.sample_plugin_id = plugin_id
        record.sample_plugin_version = plugin_version
        record.sample_node_id = node_id
        return self.store.save_session(record)

    def validate_graph(self, session_id: str) -> dict:
        record = self.store.get_session(session_id)
        commands = [
            {"command": "create_session", "session_id": self._host_session_id(session_id)},
            {"command": "set_graph_json", "session_id": self._host_session_id(session_id), "graph_json": record.graph_json},
            {"command": "validate_graph", "session_id": self._host_session_id(session_id)},
        ]
        result = self.adapter.scenario(commands, name="validate_graph").result
        return result["commands"][2]

    def start_run(self, session_id: str, run_id: str | None, workflow_name: str, write_report: bool) -> RunRecord:
        record = self.store.get_session(session_id)
        run = self.store.create_run(run_id, session_id)
        record.lifecycle = "running"
        record.active_run_id = run.run_id
        self.store.save_session(record)
        self.events.push(run.run_id, "service.run.started", "run accepted by FastAPI service")
        self.logger.info("service run started run_id=%s session_id=%s", run.run_id, session_id)
        thread = Thread(
            target=self._run_background,
            args=(record, run, workflow_name, write_report),
            daemon=True,
        )
        thread.start()
        return run

    def get_run(self, run_id: str) -> RunRecord:
        return self.store.get_run(run_id)

    def events_since(self, run_id: str, sequence: int) -> dict:
        self.store.get_run(run_id)
        data = self.events.since(run_id, sequence)
        data["ok"] = True
        data["run_id"] = run_id
        return data

    def read_snapshot(self, run_id: str) -> tuple[Path, str]:
        run = self.store.get_run(run_id)
        return self._read_run_file(run.snapshot_path, "snapshot")

    def read_report(self, run_id: str) -> tuple[Path, str]:
        run = self.store.get_run(run_id)
        return self._read_run_file(run.report_path, "report")

    def _run_background(self, session: SessionRecord, run: RunRecord, workflow_name: str, write_report: bool) -> None:
        snapshot_rel = f"service_state/runs/{run.run_id}/snapshot.json"
        report_rel = f"service_state/runs/{run.run_id}/report.html"
        run_root = self.config.workspace_root / "service_state" / "runs" / run.run_id
        run_root.mkdir(parents=True, exist_ok=True)
        commands = [
            {"command": "create_session", "session_id": self._host_session_id(session.session_id)},
        ]
        if session.sample_plugin_id:
            commands.append(
                {
                    "command": "load_installed_sample",
                    "session_id": self._host_session_id(session.session_id),
                    "plugin_id": session.sample_plugin_id,
                    "plugin_version": session.sample_plugin_version,
                    "node_id": session.sample_node_id or "sample_node",
                }
            )
        else:
            commands.append(
                {
                    "command": "set_graph_json",
                    "session_id": self._host_session_id(session.session_id),
                    "graph_json": session.graph_json,
                }
            )
        commands.extend([
            {
                "command": "run_blocking",
                "session_id": self._host_session_id(session.session_id),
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

    def _read_run_file(self, path_text: str, label: str) -> tuple[Path, str]:
        if not path_text:
            raise FileNotFoundError(f"{label} path is empty")
        path = Path(path_text).resolve()
        path.relative_to(self.config.workspace_root)
        if not path.is_file():
            raise FileNotFoundError(f"{label} file not found: {path}")
        return path, path.read_text(encoding="utf-8", errors="replace")

    @staticmethod
    def _host_session_id(session_id: str) -> str:
        return f"host.{session_id}"
