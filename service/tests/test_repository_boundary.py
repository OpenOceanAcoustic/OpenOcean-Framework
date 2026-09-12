from __future__ import annotations

import json
from pathlib import Path

from openocean_service.config import _repo_root, _source_component_version
from openocean_service.main import create_app


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]


def test_service_resolves_its_own_repository_root_and_version() -> None:
    assert _repo_root() == REPOSITORY_ROOT
    assert _source_component_version() == "0.0.1-alpha.1"


def test_checked_openapi_artifact_matches_runtime_schema(service_config) -> None:
    artifact_path = REPOSITORY_ROOT / "contracts" / "openapi.json"
    checked = json.loads(artifact_path.read_text(encoding="utf-8"))

    assert checked == create_app(service_config).openapi()
    assert checked["info"]["version"] == "openocean.service.rest.v1"
