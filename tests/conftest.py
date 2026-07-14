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
    return Path(__file__).resolve().parents[2]


@pytest.fixture
def service_config(tmp_path: Path, repo_root: Path) -> ServiceConfig:
    return ServiceConfig(
        repo_root=repo_root,
        workspace_root=tmp_path / "workspace",
        plugin_store_root=tmp_path / "store",
        app_host_path=repo_root / "bin" / "gcc-debug" / "core" / "openocean_app_host.exe",
        plugin_builder_path=repo_root / "bin" / "gcc-debug" / "builder" / "openocean_plugin_builder.exe",
        command_timeout_seconds=30.0,
    )


@pytest.fixture
def client(service_config: ServiceConfig) -> TestClient:
    app = create_app(service_config)
    with TestClient(app) as test_client:
        yield test_client
    close = getattr(app.state.engine_service.adapter, "close", None)
    if close is not None:
        close()


@pytest.fixture
def built_tools(repo_root: Path) -> dict[str, Path]:
    tools = {
        "builder": repo_root / "bin" / "gcc-debug" / "builder" / "openocean_plugin_builder.exe",
        "app_host": repo_root / "bin" / "gcc-debug" / "core" / "openocean_app_host.exe",
        "bellhop_worker": Path(
            os.getenv(
                "OPENOCEAN_BELLHOP_WORKER",
                "E:/phD_sysu/Framework/OpenOcean-Bellhop/bin/OpenOceanBellhopWorker.exe",
            )
        ),
    }
    missing = [str(path) for path in tools.values() if not path.is_file()]
    if missing:
        pytest.skip("OpenOcean C++ tools are not built: " + ", ".join(missing))
    return tools


@pytest.fixture
def core_chain_tools(repo_root: Path) -> dict[str, Path]:
    tools = {
        "builder": repo_root / "bin" / "gcc-debug" / "builder" / "openocean_plugin_builder.exe",
        "app_host": repo_root / "bin" / "gcc-debug" / "core" / "openocean_app_host.exe",
        "mock_worker": repo_root / "build" / "gcc-debug" / "cpp" / "oo_process_pool_mock_worker.exe",
    }
    missing = [str(path) for path in tools.values() if not path.is_file()]
    if missing:
        pytest.skip("OpenOcean CoreChain tools are not built: " + ", ".join(missing))
    return tools


@pytest.fixture
def bellhop_apkg(tmp_path: Path, built_tools: dict[str, Path]) -> Path:
    apkg = tmp_path / "bellhop.apkg"
    fixture_environment = os.environ.copy()
    fixture_environment["OPENOCEAN_ENABLE_TEST_FIXTURES"] = "1"
    subprocess.run(
        [
            str(built_tools["builder"]),
            "test-bellhop-fixture",
            "--output",
            str(apkg),
            "--worker",
            str(built_tools["bellhop_worker"]),
        ],
        check=True,
        capture_output=True,
        env=fixture_environment,
    )
    assert apkg.is_dir()
    yield apkg
    shutil.rmtree(apkg, ignore_errors=True)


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
