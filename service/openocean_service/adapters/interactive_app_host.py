from __future__ import annotations

from openocean_service.models.structured import parse_json, object_copy

import json
import logging
import os
import subprocess
import threading
import time
from pathlib import Path
from typing import Any

from openocean_service.adapters.host_channel import ChannelFault, HostChannel
from openocean_service.adapters.app_host import AppHostError, ScenarioResult
from openocean_service.adapters.process import ProcessExecutionError, run_process
from openocean_service.config import ServiceConfig
from openocean_service.models.contract import APP_CONTROL_CONTRACT_VERSION


APP_HOST_CONTRACT_FORMAT = "openocean.app_host.control_contract"
APP_HOST_CONTRACT_FORMAT_VERSION = 1


class InteractiveAppHostAdapter:
    def __init__(self, config: ServiceConfig, logger: logging.Logger | None = None) -> None:
        self.config = config
        self.logger = logger or logging.getLogger("openocean_service")
        self._lock = threading.Lock()
        self._next_id = 1
        self._process: subprocess.Popen[bytes] | None = None
        self._channel: HostChannel | None = None
        self.generation = 0
        self.app_host_contract: dict[str, Any] = {}

    def probe(self) -> dict:
        return self.command({"command": "probe"})

    def command(self, payload: dict[str, Any]) -> dict:
        if not isinstance(payload.get("command"), str) or not payload["command"]:
            raise AppHostError(
                "interactive host command is required",
                status={
                    "code": "InvalidArgument",
                    "message": "interactive command payload must include command",
                    "field_path": "command",
                    "suggestion": "Pass a supported app_host command.",
                },
            )
        with self._lock:
            process = self._ensure_process_locked()
            request_id = str(self._next_id)
            self._next_id += 1
            request = dict(payload)
            request["id"] = request_id
            text = json.dumps(request, ensure_ascii=False, separators=(",", ":"))
            started = time.perf_counter()
            try:
                assert self._channel is not None
                self._channel.send((text + "\n").encode("utf-8"))
                line = self._read_response_locked(request_id, payload["command"])
            except ChannelFault as exc:
                self._kill_locked()
                raise AppHostError(exc.message, status={
                    "code": exc.code, "message": exc.message,
                    "field_path": "app_host.transport",
                    "suggestion": "Inspect service logs and reconcile affected runs; do not replay them.",
                }) from exc

            duration_ms = int((time.perf_counter() - started) * 1000)
            self.logger.info(
                "interactive app_host command=%s duration_ms=%s response_bytes=%s",
                payload["command"],
                duration_ms,
                len(line.encode("utf-8")),
            )
            return self._parse_response(line, request_id, payload["command"])

    def scenario(self, commands: list[dict], *, name: str = "scenario") -> ScenarioResult:
        results: list[dict] = []
        for index, command in enumerate(commands):
            try:
                result = self.command(command)
                command_result = {
                    "command": command.get("command", ""),
                    "ok": True,
                    **result,
                    "index": index,
                }
                results.append(command_result)
            except AppHostError as exc:
                failure = {
                    "command": command.get("command", ""),
                    "ok": False,
                    "status": exc.status,
                    "index": index,
                }
                results.append(failure)
                raise AppHostError(
                    "openocean_app_host interactive scenario failed",
                    status=exc.status,
                ) from exc
        return ScenarioResult(
            stdout={"ok": True, "mode": "interactive", "name": name},
            result={"ok": True, "commands": results},
            output_path=Path(),
        )

    def is_alive(self) -> bool:
        process = self._process
        return process is not None and process.poll() is None

    def health_check(self) -> dict:
        process = self._process
        if process is None:
            return {"name": "interactive_app_host", "ok": True, "message": "not started"}
        if process.poll() is None:
            return {"name": "interactive_app_host", "ok": True, "message": "running"}
        return {
            "name": "interactive_app_host",
            "ok": False,
            "message": f"exited with {process.returncode}: {self._stderr_snapshot()}",
        }

    def close(self) -> None:
        with self._lock:
            if self._process is None:
                return
            try:
                if self._process.poll() is None and self._channel is not None:
                    request = {"id": str(self._next_id), "command": "shutdown"}
                    self._next_id += 1
                    self._channel.send((json.dumps(request) + "\n").encode("utf-8"))
                    self._channel.receive(2.0)
                    self._process.wait(timeout=2.0)
            except (ChannelFault, OSError, subprocess.TimeoutExpired):
                self.logger.warning("app_host graceful shutdown failed; terminating owned process tree")
            finally:
                self._kill_locked()

    def _ensure_ready(self) -> None:
        if not self.config.app_host_path.is_file():
            raise AppHostError(
                f"openocean_app_host not found: {self.config.app_host_path}",
                status={
                    "code": "FileNotFound",
                    "message": "openocean_app_host executable does not exist",
                    "field_path": "OPENOCEAN_APP_HOST",
                    "suggestion": "Build the C++ project with cmake --build --preset gcc-debug.",
                },
            )
        self.config.workspace_root.mkdir(parents=True, exist_ok=True)

    def _ensure_process_locked(self) -> subprocess.Popen[bytes]:
        self._ensure_ready()
        if self._process is not None:
            if self._process.poll() is None:
                return self._process
            self.logger.warning(
                "interactive app_host exited unexpectedly returncode=%s; "
                "starting a fresh host (in-flight runs still require reconciliation)",
                self._process.returncode,
            )
            self._kill_locked()
        self.app_host_contract = self._load_contract_locked()
        args = [
            str(self.config.app_host_path),
            "interactive",
            "--workspace",
            str(self.config.workspace_root),
            "--plugin-store",
            str(self.config.plugin_store_root),
        ]
        self._process = subprocess.Popen(
            args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            start_new_session=os.name == "posix",
        )
        self.generation += 1
        self._channel = HostChannel(self._process, self.config.max_stdout_bytes, self.config.max_stderr_bytes)
        self.logger.info("interactive app_host started pid=%s", self._process.pid)
        return self._process

    def _load_contract_locked(self) -> dict[str, Any]:
        try:
            result = run_process(
                [str(self.config.app_host_path), "contract", "--json"],
                timeout_seconds=self.config.command_timeout_seconds,
                max_stdout_bytes=self.config.max_stdout_bytes,
                max_stderr_bytes=self.config.max_stderr_bytes,
            )
        except ProcessExecutionError as exc:
            raise AppHostError(
                "openocean_app_host contract probe failed",
                status={
                    "code": "ProcessFailed",
                    "message": str(exc),
                    "field_path": "app_host.contract",
                    "suggestion": "Install a compatible OpenOcean Framework bundle.",
                },
            ) from exc

        if result.returncode != 0 or result.stdout_truncated or result.stderr_truncated:
            raise AppHostError(
                "openocean_app_host contract probe failed",
                status={
                    "code": "FailedPrecondition",
                    "message": (
                        f"contract probe returned {result.returncode}; "
                        f"stdout_truncated={result.stdout_truncated}; "
                        f"stderr_truncated={result.stderr_truncated}"
                    ),
                    "field_path": "app_host.contract",
                    "suggestion": "Install a compatible OpenOcean Framework bundle.",
                },
            )
        try:
            contract = object_copy(parse_json(result.stdout))
        except ValueError as exc:
            raise AppHostError(
                "openocean_app_host contract is not JSON",
                status={
                    "code": "JsonSyntax",
                    "message": str(exc),
                    "field_path": "app_host.contract",
                    "suggestion": "Install a compatible OpenOcean Framework bundle.",
                },
            ) from exc
        return validate_app_host_contract(contract)

    def _read_response_locked(self, request_id: str, command: str) -> str:
        assert self._channel is not None
        return self._channel.receive(self.config.command_timeout_seconds)

    def _parse_response(self, line: str, request_id: str, command: str) -> dict:
        try:
            response = object_copy(parse_json(line))
        except ValueError as exc:
            self._kill_locked()
            raise AppHostError(
                "interactive app_host stdout is not JSON",
                status={
                    "code": "JsonSyntax",
                    "message": str(exc),
                    "field_path": "app_host.stdout",
                    "suggestion": "Inspect app_host build and service logs.",
                },
            ) from exc
        if not isinstance(response, dict):
            self._kill_locked()
            raise AppHostError(
                "interactive app_host response is not an object",
                status={
                    "code": "TypeMismatch",
                    "message": "host response must be a JSON object",
                    "field_path": "app_host.stdout",
                    "suggestion": "Inspect app_host protocol implementation.",
                },
            )
        if response.get("id") != request_id:
            self._kill_locked()
            raise AppHostError(
                "interactive app_host response id mismatch",
                status={
                    "code": "FailedPrecondition",
                    "message": f"expected id {request_id}, got {response.get('id')}",
                    "field_path": "app_host.stdout.id",
                    "suggestion": "Restart the service; protocol stream is out of sync.",
                },
            )
        if response.get("command") != command:
            self._kill_locked()
            raise AppHostError(
                "interactive app_host response command mismatch",
                status={
                    "code": "FailedPrecondition",
                    "message": f"expected command {command}, got {response.get('command')}",
                    "field_path": "app_host.stdout.command",
                    "suggestion": "Restart the service; protocol stream is out of sync.",
                },
            )
        if not response.get("ok", False):
            raise AppHostError(
                "interactive app_host command failed",
                status=response.get("status")
                or {
                    "code": "ProcessFailed",
                    "message": "host returned ok=false",
                    "field_path": "app_host.response",
                    "suggestion": "Inspect host status.",
                },
            )
        result = response.get("result", {})
        return result if isinstance(result, dict) else {"value": result}

    def _stderr_snapshot(self) -> str:
        return self._channel.stderr_snapshot() if self._channel is not None else ""

    def _kill_locked(self) -> None:
        channel = self._channel
        self._channel = None
        self._process = None
        if channel is not None:
            try:
                channel.close()
            except (OSError, RuntimeError, subprocess.TimeoutExpired):
                self.logger.exception("app_host generation=%s resource cleanup failed", self.generation)



def validate_app_host_contract(contract: Any) -> dict[str, Any]:
    if not isinstance(contract, dict):
        raise _contract_error("contract document must be a JSON object", "app_host.contract")
    expected = {
        "format": APP_HOST_CONTRACT_FORMAT,
        "format_version": APP_HOST_CONTRACT_FORMAT_VERSION,
        "contract_version": APP_CONTROL_CONTRACT_VERSION,
        "transport": "ndjson_stdio",
    }
    for field, value in expected.items():
        if contract.get(field) != value:
            raise _contract_error(
                f"expected {field}={value!r}, got {contract.get(field)!r}",
                f"app_host.contract.{field}",
            )
    commands = contract.get("commands")
    if not isinstance(commands, list) or not commands:
        raise _contract_error(
            "contract commands must be a non-empty array",
            "app_host.contract.commands",
        )
    framework_version = contract.get("framework_version")
    if not isinstance(framework_version, str) or not framework_version:
        raise _contract_error(
            "framework_version must be a non-empty string",
            "app_host.contract.framework_version",
        )
    return dict(contract)


def _contract_error(message: str, field_path: str) -> AppHostError:
    return AppHostError(
        "incompatible openocean_app_host control contract",
        status={
            "code": "FailedPrecondition",
            "message": message,
            "field_path": field_path,
            "suggestion": "Install a Framework bundle that provides openocean.app_host.control.v1.",
        },
    )
