from __future__ import annotations

import os
from dataclasses import dataclass
from pathlib import Path


def _repo_root() -> Path:
    return Path(__file__).resolve().parents[2]


@dataclass(frozen=True)
class ServiceConfig:
    repo_root: Path
    workspace_root: Path
    plugin_store_root: Path
    app_host_path: Path
    plugin_builder_path: Path | None = None
    ui_dist_root: Path | None = None
    command_timeout_seconds: float = 120.0
    max_stdout_bytes: int = 8 * 1024 * 1024
    max_stderr_bytes: int = 256 * 1024
    log_max_bytes: int = 1024 * 1024
    log_backup_count: int = 3

    @property
    def service_state_root(self) -> Path:
        return self.workspace_root / "service_state"

    @property
    def scenarios_root(self) -> Path:
        return self.service_state_root / "scenarios"

    @property
    def results_root(self) -> Path:
        return self.service_state_root / "results"

    @property
    def sessions_root(self) -> Path:
        return self.service_state_root / "sessions"

    @property
    def runs_root(self) -> Path:
        return self.service_state_root / "runs"

    @property
    def logs_root(self) -> Path:
        return self.service_state_root / "logs"

    @property
    def uploads_root(self) -> Path:
        return self.service_state_root / "uploads"

    @property
    def plugin_builds_root(self) -> Path:
        return self.service_state_root / "plugin_builds"

    @property
    def service_log_path(self) -> Path:
        return self.logs_root / "openocean_service.log"


def load_config() -> ServiceConfig:
    repo_root = Path(os.getenv("OPENOCEAN_REPO_ROOT", str(_repo_root()))).resolve()
    workspace_root = Path(
        os.getenv("OPENOCEAN_SERVICE_WORKSPACE", str(repo_root / "service_workspace"))
    ).resolve()
    plugin_store_root = Path(
        os.getenv("OPENOCEAN_PLUGIN_STORE", str(workspace_root / "plugin_store"))
    ).resolve()
    app_host_path = Path(
        os.getenv(
            "OPENOCEAN_APP_HOST",
            str(repo_root / "bin" / "core" / "openocean_app_host.exe"),
        )
    ).resolve()
    default_builder = repo_root / "bin" / "builder" / "openocean_plugin_builder.exe"
    debug_builder = repo_root / "bin" / "gcc-debug" / "builder" / "openocean_plugin_builder.exe"
    if debug_builder.is_file():
        default_builder = debug_builder
    plugin_builder_path = Path(
        os.getenv(
            "OPENOCEAN_PLUGIN_BUILDER",
            str(default_builder),
        )
    ).resolve()
    ui_dist_value = os.getenv("OPENOCEAN_UI_DIST")
    ui_dist_root = Path(ui_dist_value).resolve() if ui_dist_value else None
    return ServiceConfig(
        repo_root=repo_root,
        workspace_root=workspace_root,
        plugin_store_root=plugin_store_root,
        app_host_path=app_host_path,
        plugin_builder_path=plugin_builder_path,
        ui_dist_root=ui_dist_root,
    )
