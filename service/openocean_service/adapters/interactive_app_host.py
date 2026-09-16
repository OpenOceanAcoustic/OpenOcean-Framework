from __future__ import annotations

from openocean_service.models.structured import parse_json, object_copy

from contextlib import nullcontext
import json
import logging
import os
import subprocess
import threading
import socket
import secrets
from uuid import uuid4
import time
from pathlib import Path
from typing import Any

from openocean_service.adapters.host_channel import ChannelFault, HostChannel
from openocean_service.adapters.multiplex_channel import MultiplexHostChannel
from openocean_service.adapters.local_control_channel import LocalControlChannel, accept_control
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
        self._legacy_lock = threading.Lock()
        self._next_id = 1
        self._process: subprocess.Popen[bytes] | None = None
        self._channel: HostChannel | None = None
        self._control_channel: LocalControlChannel | None = None
        self.generation = 0
        self.app_host_contract: dict[str, Any] = {}

    def probe(self) -> dict:
        # command() validates the success envelope and returns only its result.
        # The probe interface also serves the one-shot adapter and includes ok.
        result = self.command({"command": "probe"})
        return {"ok": True, **result}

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
        started = time.monotonic()
        deadline = started + self.config.command_timeout_seconds
        with self._lock:
            self._ensure_process_locked()
            request_id = payload.get("id", uuid4().hex)
            if not isinstance(request_id, str) or not request_id or len(request_id.encode("utf-8")) > 4096:
                raise ValueError("Request identity must be a nonempty string of at most 4096 bytes")
            self._next_id += 1
            channel = self._channel
            generation = self.generation
            independent = self._control_channel is not None
            wire_command = payload["command"]
            if self._control_channel is not None and wire_command in {
                "request_cancel", "request_pause", "run_status", "run_status_light", "performance_policy", "ping", "command_receipt", "faults"
            }:
                channel = self._control_channel
                if wire_command == "run_status":
                    wire_command = "run_status_light"
            elif channel is not None and channel._fault is not None and self._control_channel is not None:
                raise AppHostError("Ordinary host channel requires recovery; control remains available", status={
                    "code": "ResourceExhausted", "field_path": "run.admission", "delivery_state": "not_sent",
                    "message": "Ordinary transport failed; use control to cancel or reconcile existing work."})
        assert channel is not None
        request = dict(payload)
        request["id"] = request_id
        request["command"] = wire_command
        if independent:
            request["host_generation"] = generation
            request["required_capabilities"] = list(dict.fromkeys([*request.get("required_capabilities", []), "independent_control.v1"]))
        multiplex = isinstance(channel, MultiplexHostChannel)
        if multiplex:
            request["required_capabilities"] = list(dict.fromkeys([*request.get("required_capabilities", []), "concurrent_commands.v1"]))
            request["deadline_unix_ms"] = int((time.time() + max(0, deadline - time.monotonic())) * 1000)
        text = json.dumps(request, ensure_ascii=False, separators=(",", ":")).encode("utf-8") + b"\n"
        try:
            with nullcontext() if multiplex else self._legacy_lock:
                if multiplex:
                    response = channel.exchange(request_id, wire_command, text, deadline)
                else:
                    if time.monotonic() >= deadline:
                        raise ChannelFault("DeadlineExceeded", "request expired before pipe write")
                    channel.send(text)
                    response = parse_json(channel.receive(max(0, deadline - time.monotonic())))
                return self._parse_response(response, request_id, wire_command)
        except (ChannelFault, ValueError) as exc:
            fault = exc if isinstance(exc, ChannelFault) else ChannelFault("JsonSyntax", str(exc))
            # Queue refusal and a correlated timeout do not corrupt multiplex framing.
            if not multiplex or fault.code not in {"DeadlineExceeded", "ResourceExhausted"} or channel._fault:
                with self._lock:
                    if self._control_channel is channel or (self._channel is channel and self._control_channel is None):
                        self._kill_locked()
            raise AppHostError(fault.message, status={
                "code": fault.code, "message": fault.message,
                "field_path": "app_host.transport", "request_id": request_id, "host_generation": generation,
                "suggestion": "Reconcile affected state; never automatically replay mutations.",
            }) from exc
        finally:
            self.logger.info("interactive app_host command=%s request_id=%s duration_ms=%s",
                             payload["command"], request_id, int((time.monotonic() - started) * 1000))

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
            ordinary_ok = self._channel is not None and not self._channel._fault and not self._channel._closed
            control_ok = self._control_channel is not None and not self._control_channel._fault and not self._control_channel._closed
            return {"name": "interactive_app_host", "ok": bool(ordinary_ok and (control_ok or self._control_channel is None)),
                    "message": "running" if ordinary_ok else "ordinary transport unavailable; reconciliation required",
                    "ordinary_available": bool(ordinary_ok), "independent_control_available": bool(control_ok),
                    "generation": self.generation}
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
                    encoded = (json.dumps(request) + "\n").encode("utf-8")
                    if isinstance(self._channel, MultiplexHostChannel):
                        self._channel.exchange(request["id"], "shutdown", encoded, time.monotonic() + 2.0)
                    else:
                        self._channel.send(encoded)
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
        self.generation = secrets.randbits(52) + 1
        if "concurrent_commands.v1" in self.app_host_contract.get("capabilities", []):
            self._channel = MultiplexHostChannel(self._process, self.config.max_stdout_bytes,
                                                 self.config.max_stderr_bytes, self.config.performance)
        else:
            self._channel = HostChannel(self._process, self.config.max_stdout_bytes, self.config.max_stderr_bytes)
        if "independent_control.v1" in self.app_host_contract.get("capabilities", []):
            try:
                self._connect_control_locked()
            except (OSError, ValueError, ChannelFault, AppHostError) as error:
                self._kill_locked()
                raise AppHostError("Required local control bootstrap failed", status={
                    "code": "FailedPrecondition", "field_path": "app_host.control",
                    "message": "Independent local control must be ready before run admission."}) from error
        self.logger.info("interactive app_host started pid=%s", self._process.pid)
        return self._process

    def _connect_control_locked(self) -> None:
        assert self._process is not None and isinstance(self._channel, MultiplexHostChannel)
        timeout = min(5.0, self.config.command_timeout_seconds)
        token = secrets.token_hex(32)
        request_id = uuid4().hex
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
            listener.bind(('127.0.0.1', 0))
            listener.listen(1)
            request = {"id": request_id, "command": "connect_control",
                "port": listener.getsockname()[1], "token": token, "generation": self.generation}
            wire = json.dumps(request, separators=(',', ':'), allow_nan=False).encode('utf-8') + b'\n'
            response = self._channel.exchange(request_id, 'connect_control', wire, time.monotonic() + timeout)
            self._parse_response(response, request_id, 'connect_control')
            connection = accept_control(listener, token, self.generation, timeout)
            try:
                self._control_channel = LocalControlChannel(connection, self._process.pid, self.config.performance)
            except BaseException:
                connection.close()
                raise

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

    def _parse_response(self, response: dict, request_id: str, command: str) -> dict:
        if not isinstance(response, dict):
            raise ChannelFault("TypeMismatch", "host response must be an object")
        if response.get("id") != request_id or response.get("command") != command:
            raise ChannelFault("FailedPrecondition", "host response correlation mismatch")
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
        control, self._control_channel = self._control_channel, None
        if control is not None:
            try:
                control.close()
            except (OSError, RuntimeError):
                self.logger.exception("Control generation cleanup failed")
            if self._process is not None:
                try:
                    self._process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    pass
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
