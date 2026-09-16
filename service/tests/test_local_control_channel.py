"""Focused loopback-control ownership and correlation regressions."""
import json
import socket
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import replace
import pytest
from openocean_service.adapters.local_control_channel import LocalControlChannel, accept_control
from openocean_service.adapters.host_channel import ChannelFault
from openocean_service.performance import PerformancePolicy


def pair():
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    peer = socket.create_connection(listener.getsockname())
    connection, _ = listener.accept()
    listener.close()
    connection.setblocking(False)
    peer.settimeout(2)
    return connection, peer


def test_out_of_order_control_replies_and_thread_cleanup():
    connection, peer = pair()
    channel = LocalControlChannel(connection, 123, PerformancePolicy())
    try:
        with ThreadPoolExecutor(max_workers=2) as pool:
            requests = [(str(i), "ping") for i in range(2)]
            futures = [pool.submit(channel.exchange, identity, command,
                (json.dumps({"id": identity, "command": command}) + "\n").encode(),
                time.monotonic() + 3) for identity, command in requests]
            stream = peer.makefile("rb")
            received = [json.loads(stream.readline()) for _ in requests]
            for value in reversed(received):
                peer.sendall((json.dumps(value) + "\n").encode())
            assert [future.result()["id"] for future in futures] == ["0", "1"]
            stream.close()
    finally:
        channel.close()
        peer.close()
    assert all(not thread.is_alive() for thread in channel._threads)


def test_oversize_control_request_does_not_poison_channel():
    connection, peer = pair()
    channel = LocalControlChannel(connection, 123, replace(PerformancePolicy(), control_frame_bytes=128))
    try:
        with pytest.raises(ChannelFault) as error:
            channel.exchange("bad", "ping", b"x" * 129, time.monotonic() + 1)
        assert error.value.code == "ResourceExhausted"
        assert channel._fault is None
        assert not channel._pending
    finally:
        channel.close()
        peer.close()


@pytest.mark.parametrize("generation,token", [(8, "a" * 64), (7, "b" * 64)])
def test_handshake_rejects_old_generation_or_wrong_token(generation, token):
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        with socket.create_connection(listener.getsockname()) as peer:
            peer.sendall((json.dumps({"format": "openocean.local_control.v1", "generation": generation,
                                      "token": token}) + "\n").encode())
            with pytest.raises(ValueError, match="identity mismatch"):
                accept_control(listener, "a" * 64, 7, 1)


def test_native_control_survives_normal_channel_failure(service_config):
    from openocean_service.adapters.interactive_app_host import InteractiveAppHostAdapter
    from openocean_service.adapters.app_host import AppHostError
    adapter = InteractiveAppHostAdapter(service_config)
    try:
        adapter.command({"command": "ping"})
        assert adapter._control_channel is not None
        pid = adapter._process.pid
        adapter._channel.fail("IoError", "injected ordinary channel failure")
        reply = adapter.command({"command": "ping"})
        assert reply["independent_control"] is True
        assert adapter._process.pid == pid
        with pytest.raises(AppHostError):
            adapter.command({"command": "create_session", "session_id": "must-not-start"})
        assert adapter.command({"command": "ping"})["generation"] == adapter.generation
    finally:
        adapter.close()


def test_native_control_reply_survives_blocked_stdout(service_config):
    import subprocess
    from threading import Thread
    process = subprocess.Popen([str(service_config.app_host_path), 'interactive',
        '--workspace', str(service_config.workspace_root), '--plugin-store', str(service_config.plugin_store_root)],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    peer = None
    writer = None
    try:
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            listener.listen(1)
            request = {'id': 'bootstrap', 'command': 'connect_control', 'port': listener.getsockname()[1],
                       'generation': 9, 'token': 'a' * 64}
            process.stdin.write((json.dumps(request) + '\n').encode())
            process.stdin.flush()
            peer = accept_control(listener, 'a' * 64, 9, 3)
            assert json.loads(process.stdout.readline())['ok']
        # Never read ordinary stdout again. Echoed correlation identities fill
        # the kernel pipe, exercising the actual native write deadline.
        def flood():
            try:
                for index in range(200):
                    value = {'id': str(index) + 'x' * 4096, 'command': 'ping'}
                    process.stdin.write((json.dumps(value) + '\n').encode())
                    process.stdin.flush()
            except (BrokenPipeError, OSError, ValueError):
                pass
        writer = Thread(target=flood)
        writer.start()
        peer.settimeout(1)
        received_fault = False
        end = time.monotonic() + 6
        while time.monotonic() < end:
            peer.sendall((json.dumps({'id': 'control', 'command': 'ping', 'host_generation': 9}) + '\n').encode())
            response = bytearray()
            while not response.endswith(b'\n'):
                part = peer.recv(65536)
                assert part
                response.extend(part)
            value = json.loads(response)
            assert value['ok'] and value['id'] == 'control'
            if not value['result']['ordinary_available']:
                received_fault = True
                break
            time.sleep(0.02)
        assert received_fault, 'ordinary writer did not report bounded failure'
        peer.sendall((json.dumps({'id': 'cancel', 'command': 'request_cancel',
            'host_generation': 9, 'run_id': 'absent-run'}) + '\n').encode())
        response = bytearray()
        while not response.endswith(b'\n'):
            part = peer.recv(65536)
            assert part
            response.extend(part)
        # Unknown run is rejected by the real handler, over independent I/O.
        value = json.loads(response)
        assert value['id'] == 'cancel' and value['command'] == 'request_cancel'
        assert not value['ok']
        assert value['status'].get('field_path') != 'host_generation'
        assert process.poll() is None
    finally:
        if peer is not None:
            peer.close()
        try:
            process.wait(timeout=4)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=2)
        if writer is not None:
            writer.join(2)
            assert not writer.is_alive()
        for stream in (process.stdin, process.stdout, process.stderr):
            try:
                stream.close()
            except BrokenPipeError:
                pass
