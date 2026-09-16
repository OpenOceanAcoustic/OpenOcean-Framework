"""Finite resource configuration shared with native PerformancePolicy."""
from dataclasses import dataclass, asdict, fields
from pathlib import Path
import os
from openocean_service.models.structured import parse_json

@dataclass(frozen=True)
class PerformancePolicy:
    command_queue_count: int = 128
    command_queue_bytes: int = 33554432
    control_queue_count: int = 32
    control_queue_bytes: int = 1048576
    upload_file_bytes: int = 134217728
    upload_total_bytes: int = 536870912
    upload_file_count: int = 256
    cache_bytes: int = 10737418240
    cache_entries: int = 50000
    cache_entry_bytes: int = 67108864
    inline_engine_bytes: int = 536870912
    inline_run_bytes: int = 268435456
    metadata_cache_bytes: int = 134217728
    history_cache_bytes: int = 67108864
    trace_cache_bytes: int = 67108864
    compile_nodes: int = 10000
    compile_edges: int = 50000
    compile_bytes: int = 268435456
    compile_timeout_ms: int = 30000
    io_workers: int = 8

    control_frame_bytes: int = 65536
    control_response_bytes: int = 1048576
    response_frame_bytes: int = 8388608
    response_queue_bytes: int = 33554432
    response_write_timeout_ms: int = 2000

    def __post_init__(self):
        if self.control_frame_bytes > self.control_response_bytes or self.response_frame_bytes > self.response_queue_bytes:
            raise ValueError("Response frame budget exceeds queue budget")
        for field in fields(self):
            value = getattr(self, field.name)
            if type(value) is not int or not 0 < value <= (2**63 - 1):
                raise ValueError(f"PerformancePolicy.{field.name} must be finite and positive")
        if (self.upload_file_bytes > self.upload_total_bytes or self.inline_run_bytes > self.inline_engine_bytes
                or self.cache_entry_bytes > self.cache_bytes or self.io_workers > 64):
            raise ValueError("PerformancePolicy limits are inconsistent")

    def document(self):
        return {"format": "openocean.performance-policy.v1", **asdict(self)}

    @classmethod
    def load(cls):
        location = os.environ.get("OPENOCEAN_PERFORMANCE_POLICY")
        if not location:
            return cls()
        with Path(location).open("rb") as stream:
            raw = stream.read(65537)
        if len(raw) > 65536:
            raise ValueError("PerformancePolicy file exceeds 64 KiB")
        value = parse_json(raw.decode("utf-8"))
        if not isinstance(value, dict) or value.pop("format", None) != "openocean.performance-policy.v1":
            raise ValueError("Unsupported PerformancePolicy format")
        return cls(**value)
