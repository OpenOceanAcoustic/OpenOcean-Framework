from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from openocean_service.config import ServiceConfig
from openocean_service.main import create_app


def generated_schema() -> dict:
    config = ServiceConfig(
        repo_root=ROOT,
        workspace_root=ROOT / ".openapi-workspace",
        plugin_store_root=ROOT / ".openapi-workspace" / "plugin_store",
        app_host_path=ROOT / "runtime" / "openocean_app_host.exe",
        studio_version="0.0.1-alpha.1",
    )
    return create_app(config).openapi()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument(
        "--output",
        type=Path,
        default=ROOT / "contracts" / "openapi.json",
    )
    options = parser.parse_args()
    schema = generated_schema()
    if options.check:
        if not options.output.is_file():
            print(f"missing OpenAPI artifact: {options.output}", file=sys.stderr)
            return 1
        existing = json.loads(options.output.read_text(encoding="utf-8"))
        if existing != schema:
            print("OpenAPI artifact is stale; run scripts/export_openapi.py", file=sys.stderr)
            return 1
        return 0
    options.output.parent.mkdir(parents=True, exist_ok=True)
    options.output.write_text(
        json.dumps(schema, ensure_ascii=False, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
