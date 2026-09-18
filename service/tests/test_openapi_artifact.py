from __future__ import annotations

import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_openapi_export_uses_platform_independent_lf(tmp_path: Path) -> None:
    output = tmp_path / "openapi.json"

    subprocess.run(
        [
            sys.executable,
            str(ROOT / "scripts" / "export_openapi.py"),
            "--output",
            str(output),
        ],
        cwd=ROOT,
        check=True,
    )

    artifact = output.read_bytes()
    assert artifact.endswith(b"\n")
    assert b"\r\n" not in artifact


def test_template_execution_kind_survives_http_serialization():
    from fastapi import FastAPI
    from fastapi.testclient import TestClient
    from openocean_service.models.graphs import NodeTemplatesResponse
    app = FastAPI()
    @app.get("/templates", response_model=NodeTemplatesResponse)
    def templates():
        return {"ok": True, "template_count": 1, "templates": [{
            "node_template_id": "composite", "manifest_node_id": "Composite.Run",
            "display_name": "Nested", "plugin_id": "test.composite",
            "plugin_version": "1.0.0", "abi_version": "1",
            "package_execution_kind": "blueprint_program"}]}
    response = TestClient(app).get("/templates")
    assert response.status_code == 200
    assert response.json()["templates"][0]["package_execution_kind"] == "blueprint_program"
