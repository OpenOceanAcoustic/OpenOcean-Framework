from __future__ import annotations

import os
import subprocess
import threading
import time
from dataclasses import dataclass

from .host_channel import terminate_tree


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


def run_process(args: list[str], timeout_seconds: float, max_stdout_bytes: int,
                max_stderr_bytes: int) -> ProcessResult:
    """Bound capture while reading; limits also apply to contract probes/builders."""
    if timeout_seconds <= 0 or max_stdout_bytes <= 0 or max_stderr_bytes <= 0:
        raise ValueError("process timeout and output byte limits must be positive")
    process = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               start_new_session=os.name == "posix")
    overflow = threading.Event()
    buffers = [bytearray(), bytearray()]
    truncated = [False, False]
    read_errors: list[Exception] = []

    def capture(stream, index: int, limit: int) -> None:
        try:
            while chunk := stream.read1(4096):
                remaining = limit - len(buffers[index])
                buffers[index].extend(chunk[:remaining])
                if len(chunk) > remaining:
                    truncated[index] = True
                    overflow.set()
        except (OSError, ValueError) as exc:
            read_errors.append(exc)
            overflow.set()

    readers = [threading.Thread(target=capture, args=(stream, index, limit), daemon=True)
               for index, (stream, limit) in enumerate(((process.stdout, max_stdout_bytes),
                                                       (process.stderr, max_stderr_bytes)))]
    for reader in readers:
        reader.start()
    deadline = time.monotonic() + timeout_seconds
    timed_out = False
    try:
        while process.poll() is None and not overflow.is_set():
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                timed_out = True
                break
            overflow.wait(min(0.025, remaining))
    finally:
        try:
            # Includes inherited descriptors when the leader exited before its children.
            terminate_tree(process)
            cleanup_deadline = time.monotonic() + 2.0
            for reader in readers:
                reader.join(max(0.0, cleanup_deadline - time.monotonic()))
            if any(reader.is_alive() for reader in readers):
                raise ProcessExecutionError("process pipe readers failed to terminate")
        except (OSError, RuntimeError, subprocess.TimeoutExpired) as exc:
            raise ProcessExecutionError(f"process resource cleanup failed: {exc}") from exc
        finally:
            if all(not reader.is_alive() for reader in readers):
                for stream in (process.stdout, process.stderr):
                    if stream is not None:
                        stream.close()
    result = ProcessResult(
        returncode=process.returncode, stdout=bytes(buffers[0]).decode("utf-8", errors="replace"),
        stderr=bytes(buffers[1]).decode("utf-8", errors="replace"),
        stdout_truncated=truncated[0], stderr_truncated=truncated[1],
    )
    if timed_out:
        raise ProcessExecutionError(f"process timed out after {timeout_seconds}s", result)
    if read_errors:
        raise ProcessExecutionError(f"process output read failed: {read_errors[0]}", result)
    return result
