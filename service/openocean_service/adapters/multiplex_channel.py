"""Bounded, correlated NDJSON requests owned by one process generation."""
from __future__ import annotations

from collections import deque
from dataclasses import dataclass
import os
import threading
import time
from typing import Any

from openocean_service.models.structured import parse_json
from openocean_service.performance import PerformancePolicy
from .host_channel import ChannelFault, HostChannel

CONTROL_COMMANDS = frozenset({"ping", "request_cancel", "request_pause", "run_status", "run_status_light", "performance_policy", "command_receipt", "faults"})


@dataclass
class PendingRequest:
    command: str
    payload: bytes
    deadline: float
    control: bool
    sent: bool = False
    abandoned: bool = False
    response: dict[str, Any] | None = None
    response_bytes: int = 0


class MultiplexHostChannel(HostChannel):
    def __init__(self, process, stdout_limit: int, stderr_limit: int, policy: PerformancePolicy):
        self._pending: dict[str, PendingRequest] = {}
        self._outgoing: tuple[deque[str], deque[str]] = (deque(), deque())
        self._request_bytes = [0, 0]
        self._request_counts = [0, 0]
        self._response_bytes = 0
        self._policy = policy
        # Set nonblocking before starting any writer. Python 3.12+ supports
        # anonymous pipes on both supported platforms. Never silently fall back
        # to a blocking write if the platform cannot honor this contract.
        if process.stdin is not None:
            os.set_blocking(process.stdin.fileno(), False)
        self._response_cache_limit = getattr(self, "_response_cache_limit", policy.response_queue_bytes)
        super().__init__(process, stdout_limit, stderr_limit)
        writer = threading.Thread(target=self._write_requests, name=f"app-host-{process.pid}-stdin", daemon=True)
        self._threads.append(writer)
        writer.start()

    def exchange(self, request_id: str, command: str, payload: bytes, deadline: float) -> dict[str, Any]:
        if len(payload) > self._policy.response_frame_bytes:
            raise ChannelFault("ResourceExhausted", "Ordinary request exceeds its frame budget before sending")
        control = command in CONTROL_COMMANDS
        lane = int(control)
        limits = ((self._policy.command_queue_count, self._policy.command_queue_bytes),
                  (self._policy.control_queue_count, self._policy.control_queue_bytes))
        count_limit, byte_limit = limits[lane]
        with self._condition:
            if self._fault:
                raise self._fault
            if self._closed:
                raise ChannelFault("ProcessFailed", "app_host generation is closed")
            if request_id in self._pending:
                raise ChannelFault("FailedPrecondition", "duplicate in-flight request id")
            if self._request_counts[lane] >= count_limit or len(payload) > byte_limit - self._request_bytes[lane]:
                raise ChannelFault("ResourceExhausted", f"PerformancePolicy command queue limit: {count_limit} requests / {byte_limit} bytes; request={len(payload)} bytes")
            entry = PendingRequest(command, payload, deadline, control)
            self._pending[request_id] = entry
            self._request_counts[lane] += 1
            self._request_bytes[lane] += len(payload)
            self._outgoing[lane].append(request_id)
            self._condition.notify_all()
            while entry.response is None and not self._fault and not self._closed:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    # A sent mutation is never replayed. Keep its correlation slot
                    # until its late response arrives or this generation is retired.
                    entry.abandoned = True
                    if not entry.sent:
                        self._outgoing[lane].remove(request_id)
                        self._release(request_id)
                    raise ChannelFault("DeadlineExceeded", f"request_id={request_id} timed out; sent={entry.sent}; reconcile state before retrying a mutation")
                self._condition.wait(remaining)
            if self._fault:
                raise self._fault
            if entry.response is None:
                raise ChannelFault("ProcessFailed", "app_host stdout closed")
            result = entry.response
            self._release(request_id)
            return result

    def _release(self, request_id: str) -> None:
        entry = self._pending.pop(request_id)
        lane = int(entry.control)
        self._request_counts[lane] -= 1
        self._request_bytes[lane] -= len(entry.payload)
        self._response_bytes -= entry.response_bytes

    def _accept_line(self, line: bytes) -> bool:
        try:
            response = parse_json(line.decode("utf-8", errors="strict"))
            if not isinstance(response, dict) or not isinstance(response.get("id"), str):
                raise ValueError("response requires an object with a string id")
        except (ValueError, UnicodeError) as exc:
            self.fail("JsonSyntax", f"invalid AppHost response: {exc}")
            return False
        with self._condition:
            entry = self._pending.get(response["id"])
            if entry is None or not entry.sent or entry.response is not None or response.get("command") != entry.command:
                self.fail("FailedPrecondition", "unknown, duplicate or mismatched AppHost response")
                return False
            if entry.abandoned:
                self._release(response["id"])
            else:
                if len(line) > self._response_cache_limit - self._response_bytes:
                    self.fail("ResourceExhausted", "aggregate AppHost response cache exceeded max_stdout_bytes")
                    return False
                entry.response = response
                entry.response_bytes = len(line)
                self._response_bytes += len(line)
            self._condition.notify_all()
        return True

    def _write_requests(self) -> None:
        try:
            while True:
                with self._condition:
                    self._condition.wait_for(lambda: self._fault or self._closed or any(self._outgoing))
                    if self._fault or self._closed:
                        return
                    lane = 1 if self._outgoing[1] else 0
                    request_id = self._outgoing[lane].popleft()
                    entry = self._pending[request_id]
                    if time.monotonic() >= entry.deadline:
                        # Notify the waiting caller without writing an expired mutation.
                        entry.response = {"id": request_id, "command": entry.command, "ok": False,
                                          "status": {"code": "DeadlineExceeded", "message": "request expired before pipe write"}}
                        self._condition.notify_all()
                        continue
                    entry.sent = True
                    payload = entry.payload
                self._write_payload(payload, entry.deadline)
        except (OSError, ValueError) as exc:
            self.fail("IoError", f"AppHost pipe write failed: {exc}")

    def _write_payload(self, payload: bytes, deadline: float) -> None:
        assert self.process.stdin is not None
        descriptor = self.process.stdin.fileno()
        deadline = min(deadline, time.monotonic() + self._policy.response_write_timeout_ms / 1000)
        view = memoryview(payload)
        while view:
            with self._condition:
                if self._fault or self._closed:
                    raise OSError("Ordinary request transport closed during write")
                if time.monotonic() >= deadline:
                    raise TimeoutError("Ordinary request pipe write exceeded its deadline; outcome unknown")
            try:
                count = os.write(descriptor, view)
            except BlockingIOError:
                # Condition wait is bounded and fault/close wakes it immediately;
                # select() does not support Windows anonymous pipe handles.
                with self._condition:
                    if not self._fault and not self._closed:
                        self._condition.wait(max(0, min(0.01, deadline - time.monotonic())))
                continue
            except InterruptedError:
                continue
            if count <= 0:
                raise OSError("Ordinary request pipe stopped accepting bytes")
            view = view[count:]
