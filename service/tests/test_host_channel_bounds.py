"""Negative transport regressions added during decomposition; execution deferred."""
from __future__ import annotations

import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from threading import Event

import pytest

from openocean_service.adapters.host_channel import ChannelFault, HostChannel
from openocean_service.services.engine.transactions import SessionTransactions


def channel_for(program: str, *, limit: int = 128) -> HostChannel:
    process = subprocess.Popen(
        [sys.executable, "-u", "-c", "import sys\nsys.stdin.buffer.readline()\n" + program],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        start_new_session=os.name == "posix",
    )
    channel = HostChannel(process, limit, 32)
    channel.send(b"request\n")
    return channel


def test_output_is_rejected_before_newline_or_eof() -> None:
    channel = channel_for("import time\nsys.stdout.buffer.write(b'x' * 4096)\nsys.stdout.flush()\ntime.sleep(60)")
    try:
        with pytest.raises(ChannelFault) as error:
            channel.receive(2)
        assert error.value.code == "ResourceExhausted"
    finally:
        channel.close()
    assert all(not thread.is_alive() for thread in channel._threads)


def test_flood_fault_cannot_block_on_full_response_slot() -> None:
    channel = channel_for("sys.stdout.write('first\\nsecond\\nthird\\n')\nsys.stdout.flush()")
    try:
        # Join the reader to force the queue-full condition before consuming a response.
        channel._threads[0].join(2)
        assert not channel._threads[0].is_alive()
        with pytest.raises(ChannelFault) as error:
            channel.receive(2)
        assert error.value.code == "ResourceExhausted"
    finally:
        channel.close()


def test_byte_framing_accepts_exact_limit_and_rejects_partial_utf8() -> None:
    channel = channel_for("sys.stdout.buffer.write(('声' * 4 + '\\n').encode())", limit=12)
    try:
        assert channel.receive(2) == "声" * 4
    finally:
        channel.close()
    invalid = channel_for("sys.stdout.buffer.write(b'\\xff\\n')")
    try:
        with pytest.raises(ChannelFault) as error:
            invalid.receive(2)
        assert error.value.code == "JsonSyntax"
    finally:
        invalid.close()


def test_generation_buffers_and_faults_are_isolated() -> None:
    retired = channel_for("sys.stderr.write('old-generation')\nsys.stdout.write('old\\n')")
    current = channel_for("sys.stderr.write('new-generation')\nsys.stdout.write('new\\n')")
    try:
        assert retired.receive(2) == "old"
        retired.fail("IoError", "late retired-reader failure")
        assert current.receive(2) == "new"
        current._threads[1].join(2)
        assert "old-generation" not in current.stderr_snapshot()
    finally:
        retired.close()
        current.close()


def test_stderr_budget_counts_bytes_without_waiting_for_newline() -> None:
    channel = channel_for("sys.stderr.buffer.write(('声' * 4096).encode())\nsys.stderr.flush()\nsys.stdout.write('ok\\n')")
    try:
        assert channel.receive(2) == "ok"
        channel._threads[1].join(2)
        assert len(channel._stderr) <= 32
    finally:
        channel.close()


def test_session_lock_is_retained_for_waiters_then_retired() -> None:
    transactions = SessionTransactions()
    entered = Event()
    def waiting():
        entered.set()
        with transactions.acquire("shared"):
            assert "shared" in transactions._locks
    with ThreadPoolExecutor(max_workers=1) as pool:
        with transactions.acquire("shared"):
            pending = pool.submit(waiting)
            assert entered.wait(2)
            with transactions.acquire("shared"):
                assert "shared" in transactions._locks
        pending.result(timeout=2)
    assert transactions._locks == {}
    for index in range(100):
        with pytest.raises(RuntimeError), transactions.acquire(str(index)):
            raise RuntimeError("failed transaction")
    assert transactions._locks == {}


def test_one_shot_probe_capture_is_bounded_before_process_exit() -> None:
    from openocean_service.adapters.process import run_process
    result = run_process(
        [sys.executable, "-u", "-c", "import sys,time; sys.stdout.write('x'*4096); sys.stdout.flush(); time.sleep(60)"],
        timeout_seconds=2, max_stdout_bytes=32, max_stderr_bytes=32,
    )
    assert result.stdout_truncated
    assert len(result.stdout.encode()) == 32
