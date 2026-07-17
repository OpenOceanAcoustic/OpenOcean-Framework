from __future__ import annotations

import argparse
from collections.abc import Sequence

import uvicorn

from openocean_service.config import load_config


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="openocean_service",
        description="Run the local OpenOcean Studio control plane.",
    )
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument(
        "--log-level",
        choices=("critical", "error", "warning", "info", "debug", "trace"),
        default="info",
    )
    parser.add_argument("--version", action="store_true")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    options = _parser().parse_args(argv)
    if options.version:
        print(f"openocean_service {load_config().product_version}")
        return 0
    if not 1 <= options.port <= 65535:
        _parser().error("--port must be between 1 and 65535")

    from openocean_service.main import app

    uvicorn.run(
        app,
        host="127.0.0.1",
        port=options.port,
        log_level=options.log_level,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
