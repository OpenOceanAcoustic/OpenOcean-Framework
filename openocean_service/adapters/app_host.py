from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from uuid import uuid4

from openocean_service.adapters.process import ProcessExecutionError, run_process
from openocean_service.config import ServiceConfig


class AppHostError(RuntimeError):
    def __init__(
        self,
        message: str,
        *,
        status: dict | None = None,
        stdout: str = "",
        stderr: str = "",
        returncode: int | None = None,
    ) -> None:
        super().__init__(message)
        self.status = status or {
            "code": "AppHostError",
            "message": message,
            "field_path": "app_host",
            "suggestion": "Inspect openocean_app_host execution output.",
        }
        self.stdout = stdout
        self.stderr = stderr
        self.returncode = returncode


@dataclass
class ScenarioResult:
    stdout: dict
    result: dict
    output_path: Path


class AppHostAdapter:
    def __init__(self, config: ServiceConfig) -> None:
        self.config = config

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
        self.config.scenarios_root.mkdir(parents=True, exist_ok=True)
        self.config.results_root.mkdir(parents=True, exist_ok=True)

    def probe(self) -> dict:
        self._ensure_ready()
        args = [
            str(self.config.app_host_path),
            "probe",
            "--workspace",
            str(self.config.workspace_root),
            "--plugin-store",
            str(self.config.plugin_store_root),
        ]
        return self._run_json_command(args)

    def scenario(self, commands: list[dict], *, name: str = "scenario") -> ScenarioResult:
        self._ensure_ready()
        token = f"{name}_{uuid4().hex}"
        scenario_path = self.config.scenarios_root / f"{token}.json"
        output_path = self.config.results_root / f"{token}.result.json"
        scenario_path.write_text(
            json.dumps({"commands": commands}, ensure_ascii=False),
            encoding="utf-8",
        )
        args = [
            str(self.config.app_host_path),
            "scenario",
            str(scenario_path),
            "--workspace",
            str(self.config.workspace_root),
            "--plugin-store",
            str(self.config.plugin_store_root),
            "--out",
            str(output_path),
        ]
        stdout = self._run_json_command(args, allow_nonzero=True)
        if not output_path.is_file():
            status = stdout.get("status") if isinstance(stdout, dict) else None
            raise AppHostError(
                "openocean_app_host did not write scenario result",
                status=status,
            )
        result = json.loads(output_path.read_text(encoding="utf-8"))
        if not result.get("ok", False):
            failed = result.get("failed_index")
            command_result = {}
            if isinstance(failed, int) and failed < len(result.get("commands", [])):
                command_result = result["commands"][failed]
            raise AppHostError(
                "openocean_app_host scenario failed",
                status=command_result.get("status")
                or result.get("status")
                or {
                    "code": "AppHostScenarioFailed",
                    "message": "scenario returned ok=false",
                    "field_path": "commands",
                    "suggestion": "Inspect command result status.",
                },
            )
        return ScenarioResult(stdout=stdout, result=result, output_path=output_path)

    def _run_json_command(self, args: list[str], *, allow_nonzero: bool = False) -> dict:
        try:
            completed = run_process(
                args,
                timeout_seconds=self.config.command_timeout_seconds,
                max_stdout_bytes=self.config.max_stdout_bytes,
                max_stderr_bytes=self.config.max_stderr_bytes,
            )
        except ProcessExecutionError as exc:
            raise AppHostError(str(exc)) from exc
        if completed.stdout_truncated or completed.stderr_truncated:
            raise AppHostError(
                "openocean_app_host output exceeded service limits",
                status={
                    "code": "ResourceExhausted",
                    "message": "host stdout or stderr exceeded service limit",
                    "field_path": "app_host.output",
                    "suggestion": "Reduce payload size or inspect host logs directly.",
                },
                stdout=completed.stdout,
                stderr=completed.stderr,
                returncode=completed.returncode,
            )
        try:
            parsed = json.loads(completed.stdout)
        except json.JSONDecodeError as exc:
            raise AppHostError(
                "openocean_app_host stdout is not JSON",
                status={
                    "code": "JsonSyntax",
                    "message": "host stdout is not a JSON object",
                    "field_path": "app_host.stdout",
                    "suggestion": "Inspect app_host stderr and build state.",
                },
                stdout=completed.stdout,
                stderr=completed.stderr,
                returncode=completed.returncode,
            ) from exc
        if completed.returncode != 0 and allow_nonzero:
            return parsed
        if completed.returncode != 0:
            raise AppHostError(
                "openocean_app_host returned non-zero exit",
                status=parsed.get("status")
                or {
                    "code": "ProcessFailed",
                    "message": "host process returned non-zero exit",
                    "field_path": "app_host.returncode",
                    "suggestion": "Inspect host JSON status.",
                },
                stdout=completed.stdout,
                stderr=completed.stderr,
                returncode=completed.returncode,
            )
        return parsed
