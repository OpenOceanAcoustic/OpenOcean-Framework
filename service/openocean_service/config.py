from __future__ import annotations

import os
import platform
import sys
from dataclasses import dataclass, field
from openocean_service.performance import PerformancePolicy
from pathlib import Path


def _repo_root() -> Path:
    return Path(__file__).resolve().parents[1]


def _source_component_version() -> str:
    candidates = [_repo_root() / "VERSION"]
    if getattr(sys, "frozen", False):
        executable_root = Path(sys.executable).resolve().parent
        candidates.insert(0, executable_root / "_internal" / "VERSION")
        candidates.insert(0, executable_root / "VERSION")
    frozen_root = getattr(sys, "_MEIPASS", None)
    if frozen_root:
        candidates.insert(0, Path(frozen_root) / "VERSION")
    for version_path in candidates:
        if version_path.is_file():
            return version_path.read_text(encoding="utf-8").strip() or "unknown"
    return "unknown"


@dataclass(frozen=True)
class ServiceConfig:
    repo_root: Path
    workspace_root: Path
    plugin_store_root: Path
    app_host_path: Path
    service_version: str = field(default_factory=_source_component_version)
    product_version: str = field(default_factory=_source_component_version)
    studio_version: str = "unknown"
    source_commit: str = "development"
    build_type: str = "Development"
    target_arch: str = platform.machine() or "unknown"
    plugin_builder_path: Path | None = None
    ui_dist_root: Path | None = None
    performance: PerformancePolicy = field(default_factory=PerformancePolicy.load)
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
            str(repo_root / "runtime" / ("openocean_app_host.exe" if os.name == "nt" else "openocean_app_host")),
        )
    ).resolve()
    default_builder = repo_root / "runtime" / ("openocean_plugin_builder.exe" if os.name == "nt" else "openocean_plugin_builder")
    plugin_builder_path = Path(
        os.getenv(
            "OPENOCEAN_PLUGIN_BUILDER",
            str(default_builder),
        )
    ).resolve()
    ui_dist_value = os.getenv("OPENOCEAN_UI_DIST")
    ui_dist_root = Path(ui_dist_value).resolve() if ui_dist_value else None
    version_path = repo_root / "VERSION"
    product_version = os.getenv("OPENOCEAN_PRODUCT_VERSION", "").strip()
    if not product_version and version_path.is_file():
        product_version = version_path.read_text(encoding="utf-8").strip()
    if not product_version:
        product_version = _source_component_version()
    return ServiceConfig(
        repo_root=repo_root,
        workspace_root=workspace_root,
        plugin_store_root=plugin_store_root,
        app_host_path=app_host_path,
        product_version=product_version,
        service_version=(
            os.getenv("OPENOCEAN_SERVICE_VERSION", "").strip()
            or _source_component_version()
        ),
        studio_version=(
            os.getenv("OPENOCEAN_STUDIO_VERSION", "").strip() or "unknown"
        ),
        source_commit=os.getenv("OPENOCEAN_SOURCE_COMMIT", "development").strip() or "development",
        build_type=os.getenv("OPENOCEAN_BUILD_TYPE", "Development").strip() or "Development",
        target_arch=os.getenv("OPENOCEAN_TARGET_ARCH", platform.machine() or "unknown").strip() or "unknown",
        plugin_builder_path=plugin_builder_path,
        ui_dist_root=ui_dist_root,
    )
