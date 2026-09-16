"""Generation-owned loopback control I/O reuses the normal request correlator."""
from __future__ import annotations
import hmac
import select
import socket
import time
from types import SimpleNamespace
from openocean_service.models.structured import parse_json
from .host_channel import ChannelFault
from .multiplex_channel import MultiplexHostChannel


def accept_control(listener: socket.socket, token: str, generation: int, timeout: float) -> socket.socket:
    listener.settimeout(timeout)
    connection, address = listener.accept()
    try:
        if address[0] != '127.0.0.1':
            raise ValueError('Control peer is not loopback')
        connection.settimeout(timeout)
        hello = bytearray()
        deadline = time.monotonic() + timeout
        while not hello.endswith(b'\n'):
            connection.settimeout(max(0.001, deadline - time.monotonic()))
            byte = connection.recv(1)
            if not byte or len(hello) >= 4096 or time.monotonic() >= deadline:
                raise ValueError('Control handshake exceeded its framing or time budget')
            hello.extend(byte)
        value = parse_json(hello.decode('utf-8'))
        if (not isinstance(value, dict) or value.get('format') != 'openocean.local_control.v1'
                or value.get('generation') != generation or not isinstance(value.get('token'), str)
                or not hmac.compare_digest(value['token'], token)):
            raise ValueError('Control handshake identity mismatch')
        connection.setblocking(False)
        return connection
    except BaseException:
        connection.close()
        raise


class LocalControlChannel(MultiplexHostChannel):
    def __init__(self, connection: socket.socket, pid: int, policy):
        self._socket = connection
        self._frame_limit = policy.control_frame_bytes
        self._write_timeout = policy.response_write_timeout_ms / 1000
        self._response_cache_limit = policy.control_response_bytes
        # This is a stream view, not a second process. All correlation and queue
        # state remains in MultiplexHostChannel; only platform I/O is replaced.
        streams = SimpleNamespace(pid=pid, stdin=None, stdout=None, stderr=None)
        super().__init__(streams, policy.control_frame_bytes, 1, policy)

    def exchange(self, request_id, command, payload, deadline):
        if len(payload) > self._frame_limit:
            raise ChannelFault("ResourceExhausted", "Control request exceeds its frame budget before sending")
        return super().exchange(request_id, command, payload, deadline)

    def _read_stderr(self):
        # The ordinary channel is the sole owner of the real stderr reader.
        return

    def _read_stdout(self):
        pending = bytearray()
        began = None
        try:
            while not self._closed and not self._fault:
                readable, _, _ = select.select([self._socket], [], [], 0.1)
                if not readable:
                    if began is not None and time.monotonic() - began >= self._write_timeout:
                        raise ValueError('Incomplete control response exceeded framing deadline')
                    continue
                chunk = self._socket.recv(4096)
                if not chunk:
                    self.fail('ProcessFailed', 'Control peer closed')
                    return
                for part in chunk.splitlines(keepends=True):
                    if not pending:
                        began = time.monotonic()
                    if len(pending) + len(part) > self._frame_limit:
                        raise ValueError('Control response exceeded frame byte budget')
                    pending.extend(part)
                    if pending.endswith(b'\n'):
                        if not self._accept_line(bytes(pending)):
                            return
                        pending.clear()
                        began = None
        except (OSError, ValueError) as error:
            self.fail('IoError', f'Control response failed: {error}')
        finally:
            with self._condition:
                self._closed = True
                self._condition.notify_all()

    def _write_payload(self, payload: bytes, deadline: float) -> None:
        if len(payload) > self._frame_limit:
            raise ValueError('Control request exceeds frame byte budget')
        deadline = min(deadline, time.monotonic() + self._write_timeout)
        view = memoryview(payload)
        while view:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([], [self._socket], [], remaining)[1]:
                raise TimeoutError('Control request write timed out')
            try:
                count = self._socket.send(view)
            except BlockingIOError:
                continue
            if count <= 0:
                raise OSError('Control request peer closed')
            view = view[count:]

    def close(self) -> None:
        self.fail('ProcessFailed', 'Control transport was closed')
        self._closed = True
        try:
            self._socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        deadline = time.monotonic() + 2
        for thread in self._threads:
            thread.join(max(0, deadline - time.monotonic()))
        self._socket.close()
        if any(thread.is_alive() for thread in self._threads):
            raise RuntimeError('Control channel threads exceeded cleanup deadline')
