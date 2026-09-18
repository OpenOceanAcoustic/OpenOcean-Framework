"""Small real-pipe regressions; no model process or workload execution."""
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import replace

import pytest

from openocean_service.adapters.host_channel import ChannelFault
from openocean_service.adapters.multiplex_channel import MultiplexHostChannel
from openocean_service.performance import PerformancePolicy


def stalled_channel(**policy_overrides):
    process = subprocess.Popen(
        [sys.executable, "-c", "import threading; threading.Event().wait(30)"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        start_new_session=True,
    )
    policy = replace(PerformancePolicy(), **policy_overrides)
    return MultiplexHostChannel(process, policy.response_frame_bytes, 4096, policy)


def writer(channel):
    return next(thread for thread in channel._threads if thread.name.endswith("-stdin"))


def test_stalled_pipe_writer_exits_without_killing_host():
    channel = stalled_channel(response_write_timeout_ms=100)
    try:
        with pytest.raises(ChannelFault) as raised:
            channel.exchange("mutation", "start_run", b"x" * (2 * 1024 * 1024), time.monotonic() + 3)
        assert raised.value.code == "IoError"
        assert "outcome unknown" in raised.value.message
        writer(channel).join(1)
        assert not writer(channel).is_alive()
        assert channel.process.poll() is None
        assert channel._pending["mutation"].sent
        # The correlation is retained and must be reconciled, never requeued.
        assert not any(channel._outgoing)
    finally:
        channel.close()
    assert all(not thread.is_alive() for thread in channel._threads)


def test_channel_fault_interrupts_partially_written_request():
    channel = stalled_channel(response_write_timeout_ms=2000)
    try:
        with ThreadPoolExecutor(max_workers=1) as executor:
            future = executor.submit(channel.exchange, "mutation", "start_run",
                                     b"x" * (2 * 1024 * 1024), time.monotonic() + 5)
            with channel._condition:
                assert channel._condition.wait_for(
                    lambda: "mutation" in channel._pending, timeout=1)
            channel.fail("IoError", "injected lane failure")
            with pytest.raises(ChannelFault, match="injected lane failure"):
                future.result(timeout=1)
            writer(channel).join(1)
            assert not writer(channel).is_alive()
            assert channel.process.poll() is None
    finally:
        channel.close()


def test_oversized_frame_rejected_before_reserving_or_writing():
    channel = stalled_channel(response_frame_bytes=128)
    try:
        with pytest.raises(ChannelFault) as raised:
            channel.exchange("oversized", "start_run", b"x" * 129, time.monotonic() + 1)
        assert raised.value.code == "ResourceExhausted"
        assert channel._fault is None
        assert not channel._pending
        assert not any(channel._outgoing)
    finally:
        channel.close()
