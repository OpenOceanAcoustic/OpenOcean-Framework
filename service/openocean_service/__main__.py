from __future__ import annotations

import argparse
from collections.abc import Sequence
from pathlib import Path
from threading import Event, Thread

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
    parser.add_argument(
        "--shutdown-file",
        type=Path,
        help="Exit cleanly when this local marker file appears.",
    )
    parser.add_argument("--version", action="store_true")
    return parser


def _watch_shutdown_file(path: Path, server: uvicorn.Server, stop: Event) -> None:
    while not stop.wait(0.1):
        if path.is_file():
            server.should_exit = True
            return


def main(argv: Sequence[str] | None = None) -> int:
    options = _parser().parse_args(argv)
    if options.version:
        print(f"openocean_service {load_config().service_version}")
        return 0
    if not 1 <= options.port <= 65535:
        _parser().error("--port must be between 1 and 65535")

    from openocean_service.main import app

    if options.shutdown_file is None:
        uvicorn.run(
            app,
            host="127.0.0.1",
            port=options.port,
            log_level=options.log_level,
        )
        return 0

    shutdown_file = options.shutdown_file.expanduser().resolve()
    if shutdown_file.exists() and not shutdown_file.is_file():
        _parser().error("--shutdown-file must be a file path")
    server = uvicorn.Server(uvicorn.Config(
        app,
        host="127.0.0.1",
        port=options.port,
        log_level=options.log_level,
    ))
    stop = Event()
    watcher = Thread(
        target=_watch_shutdown_file,
        args=(shutdown_file, server, stop),
        name="openocean-service-shutdown-file",
        daemon=True,
    )
    watcher.start()
    try:
        server.run()
    finally:
        stop.set()
        watcher.join(timeout=1.0)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
