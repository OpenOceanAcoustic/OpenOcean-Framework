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
