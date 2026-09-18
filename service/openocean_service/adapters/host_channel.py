"""One process generation owns all framing buffers, faults and reader threads."""
from __future__ import annotations

import os
import signal
import subprocess
import threading
import time
from dataclasses import dataclass


@dataclass
class ChannelFault(Exception):
    code: str
    message: str


class HostChannel:
    def __init__(self, process: subprocess.Popen[bytes], stdout_limit: int, stderr_limit: int):
        if stdout_limit <= 0 or stderr_limit <= 0:
            raise ValueError("host output byte limits must be positive")
        self.process = process
        self.stdout_limit = stdout_limit
        self.stderr_limit = stderr_limit
        self._condition = threading.Condition()
        self._response: bytes | None = None
        self._fault: ChannelFault | None = None
        self._closed = False
        self._awaiting_response = False
        self._stderr = bytearray()
        self._threads = [
            threading.Thread(target=self._read_stdout, name=f"app-host-{process.pid}-stdout", daemon=True),
            threading.Thread(target=self._read_stderr, name=f"app-host-{process.pid}-stderr", daemon=True),
        ]
        for thread in self._threads:
            thread.start()

    def fail(self, code: str, message: str) -> None:
        # A fault has its own slot: a response flood cannot block its delivery.
        with self._condition:
            if self._fault is None:
                self._fault = ChannelFault(code, message)
            self._condition.notify_all()

    def receive(self, timeout: float) -> str:
        deadline = time.monotonic() + timeout
        with self._condition:
            while self._response is None and self._fault is None and not self._closed:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise ChannelFault("DeadlineExceeded", "interactive app_host command timed out")
                self._condition.wait(remaining)
            if self._fault:
                raise self._fault
            if self._response is None:
                raise ChannelFault("ProcessFailed", "interactive app_host stdout closed")
            response, self._response = self._response, None
        try:
            return response.decode("utf-8", errors="strict")
        except UnicodeDecodeError as exc:
            raise ChannelFault("JsonSyntax", "interactive app_host response is not UTF-8") from exc

    def send(self, payload: bytes) -> None:
        if len(payload) > self.stdout_limit:
            raise ChannelFault("ResourceExhausted", "interactive request exceeds the byte limit")
        with self._condition:
            if self._fault is not None:
                raise self._fault
            if self._closed or self._awaiting_response or self._response is not None:
                raise ChannelFault("FailedPrecondition", "host channel is not ready for another request")
            self._awaiting_response = True
        # Pipe writes can block on a non-reading host. The command deadline waits
        # on the response condition; terminating the generation unblocks the writer.
        def write() -> None:
            try:
                assert self.process.stdin is not None
                self.process.stdin.write(payload)
                self.process.stdin.flush()
            except (OSError, ValueError) as exc:
                self.fail("IoError", f"interactive app_host pipe write failed: {exc}")
        writer = threading.Thread(target=write, name=f"app-host-{self.process.pid}-stdin", daemon=True)
        self._threads = [thread for thread in self._threads if thread.is_alive()]
        self._threads.append(writer)
        writer.start()

    def _accept_line(self, line: bytes) -> bool:
        with self._condition:
            if not self._awaiting_response or self._response is not None:
                self.fail("ResourceExhausted", "unsolicited app_host response overflow")
                return False
            self._awaiting_response = False
            self._response = line
            self._condition.notify_all()
        return True

    def _read_stdout(self) -> None:
        pending = bytearray()
        try:
            assert self.process.stdout is not None
            while chunk := self.process.stdout.read1(4096):
                # Inspect and consume chunks before a whole line can accumulate.
                for index, part in enumerate(chunk.split(b"\n")):
                    if index:
                        line = bytes(pending).rstrip(b"\r")
                        pending.clear()
                        if not self._accept_line(line):
                            return
                    if len(pending) + len(part) > self.stdout_limit:
                        self.fail("ResourceExhausted", "host response exceeded max_stdout_bytes before newline")
                        return
                    pending.extend(part)
            if pending:
                self.fail("JsonSyntax", "app_host closed an unterminated NDJSON response")
        except (OSError, ValueError) as exc:
            self.fail("IoError", f"app_host stdout read failed: {exc}")
        finally:
            with self._condition:
                self._closed = True
                self._condition.notify_all()

    def _read_stderr(self) -> None:
        try:
            assert self.process.stderr is not None
            while chunk := self.process.stderr.read1(4096):
                with self._condition:
                    self._stderr.extend(chunk)
                    del self._stderr[:-self.stderr_limit]
        except (OSError, ValueError) as exc:
            self.fail("IoError", f"app_host stderr read failed: {exc}")

    def stderr_snapshot(self) -> str:
        with self._condition:
            return bytes(self._stderr).decode("utf-8", errors="replace")

    def close(self) -> None:
        self.fail("ProcessFailed", "app_host generation was closed")
        terminate_tree(self.process)
        deadline = time.monotonic() + 2.0
        for thread in self._threads:
            thread.join(max(0.0, deadline - time.monotonic()))
        if any(thread.is_alive() for thread in self._threads):
            # Do not close buffered descriptors while a reader holds their lock.
            # Isolated channel state prevents a delayed thread touching a new host.
            raise RuntimeError("app_host pipe threads did not terminate within cleanup deadline")
        for stream in (self.process.stdin, self.process.stdout, self.process.stderr):
            if stream is not None:
                stream.close()


def terminate_tree(process: subprocess.Popen[bytes]) -> None:
    if os.name == "posix":
        try:
            # The group remains identifiable when the leader has already exited.
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    elif process.poll() is None:
        # Native AppHost manages plugin descendants with kill-on-close Job Objects.
        # Also request tree termination for Service-owned AppHost descendants.
        completed = subprocess.run(
            ["taskkill", "/PID", str(process.pid), "/T", "/F"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=2, check=False,
        )
        if completed.returncode and process.poll() is None:
            process.kill()
    try:
        process.wait(timeout=2.0)
    except subprocess.TimeoutExpired as exc:
        raise RuntimeError("app_host process did not terminate within cleanup deadline") from exc
