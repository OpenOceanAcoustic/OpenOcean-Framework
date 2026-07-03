from __future__ import annotations

import subprocess
from dataclasses import dataclass


@dataclass(frozen=True)
class ProcessResult:
    returncode: int
    stdout: str
    stderr: str
    stdout_truncated: bool = False
    stderr_truncated: bool = False


class ProcessExecutionError(RuntimeError):
    def __init__(self, message: str, result: ProcessResult | None = None) -> None:
        super().__init__(message)
        self.result = result


def run_process(
    args: list[str],
    timeout_seconds: float,
    max_stdout_bytes: int,
    max_stderr_bytes: int,
) -> ProcessResult:
    try:
        completed = subprocess.run(
            args,
            check=False,
            capture_output=True,
            timeout=timeout_seconds,
        )
    except subprocess.TimeoutExpired as exc:
        raise ProcessExecutionError(f"process timed out after {timeout_seconds}s") from exc

    stdout_bytes = completed.stdout or b""
    stderr_bytes = completed.stderr or b""
    stdout_truncated = len(stdout_bytes) > max_stdout_bytes
    stderr_truncated = len(stderr_bytes) > max_stderr_bytes
    stdout_bytes = stdout_bytes[:max_stdout_bytes]
    stderr_bytes = stderr_bytes[:max_stderr_bytes]
    return ProcessResult(
        returncode=completed.returncode,
        stdout=stdout_bytes.decode("utf-8", errors="replace"),
        stderr=stderr_bytes.decode("utf-8", errors="replace"),
        stdout_truncated=stdout_truncated,
        stderr_truncated=stderr_truncated,
    )
