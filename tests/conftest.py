from __future__ import annotations

import shutil
import subprocess
import sys
import os
from pathlib import Path

import pytest
from fastapi.testclient import TestClient

PY_ROOT = Path(__file__).resolve().parents[1]
if str(PY_ROOT) not in sys.path:
    sys.path.insert(0, str(PY_ROOT))

from openocean_service.config import ServiceConfig
from openocean_service.main import create_app


@pytest.fixture
def repo_root() -> Path:
    return Path(__file__).resolve().parents[1]


@pytest.fixture
def service_config(tmp_path: Path, repo_root: Path) -> ServiceConfig:
    app_host = Path(
        os.getenv("OPENOCEAN_APP_HOST", str(repo_root / "runtime" / "openocean_app_host.exe"))
    ).resolve()
    plugin_builder = Path(
        os.getenv(
            "OPENOCEAN_PLUGIN_BUILDER",
            str(repo_root / "runtime" / "openocean_plugin_builder.exe"),
        )
    ).resolve()
    return ServiceConfig(
        repo_root=repo_root,
        workspace_root=tmp_path / "workspace",
        plugin_store_root=tmp_path / "store",
        app_host_path=app_host,
        studio_version="0.0.1-alpha.1",
        plugin_builder_path=plugin_builder,
        command_timeout_seconds=30.0,
    )


@pytest.fixture
def client(service_config: ServiceConfig) -> TestClient:
    if not service_config.app_host_path.is_file():
        pytest.skip("Framework AppHost bundle is not configured")
    app = create_app(service_config)
    with TestClient(app) as test_client:
        yield test_client
    close = getattr(app.state.engine_service.adapter, "close", None)
    if close is not None:
        close()


@pytest.fixture
def core_chain_tools(repo_root: Path) -> dict[str, Path]:
    tools = {
        "builder": Path(os.getenv("OPENOCEAN_PLUGIN_BUILDER", str(repo_root / "runtime" / "openocean_plugin_builder.exe"))).resolve(),
        "app_host": Path(os.getenv("OPENOCEAN_APP_HOST", str(repo_root / "runtime" / "openocean_app_host.exe"))).resolve(),
        "mock_worker": Path(os.getenv("OPENOCEAN_MOCK_WORKER", str(repo_root / "runtime" / "oo_process_pool_mock_worker.exe"))).resolve(),
    }
    missing = [str(path) for path in tools.values() if not path.is_file()]
    if missing:
        pytest.skip("OpenOcean CoreChain tools are not built: " + ", ".join(missing))
    return tools


@pytest.fixture
def core_chain_apkg(tmp_path: Path, core_chain_tools: dict[str, Path]) -> Path:
    apkg = tmp_path / "core-chain.apkg"
    subprocess.run(
        [
            str(core_chain_tools["builder"]),
            "core-chain",
            "--output",
            str(apkg),
            "--worker",
            str(core_chain_tools["mock_worker"]),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    assert apkg.is_dir()
    yield apkg
    shutil.rmtree(apkg, ignore_errors=True)
