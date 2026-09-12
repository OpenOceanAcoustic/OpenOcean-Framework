from __future__ import annotations

from threading import Event, Thread

from openocean_service.state.memory_store import FileBackedStateStore


def test_session_read_waits_for_atomic_write(service_config) -> None:
    store = FileBackedStateStore(service_config)
    record = store.create_session("serialized.session")
    record.lifecycle = "updated"

    write_started = Event()
    allow_write = Event()
    read_finished = Event()
    observed: list[str] = []
    original_write = store._write_json

    def blocking_write(path, data) -> None:
        write_started.set()
        assert allow_write.wait(timeout=2.0)
        original_write(path, data)

    store._write_json = blocking_write  # type: ignore[method-assign]

    writer = Thread(target=store.save_session, args=(record,))
    writer.start()
    assert write_started.wait(timeout=2.0)

    def read_session() -> None:
        observed.append(store.get_session(record.session_id).lifecycle)
        read_finished.set()

    reader = Thread(target=read_session)
    reader.start()

    read_was_blocked = not read_finished.wait(timeout=0.1)
    allow_write.set()
    writer.join(timeout=2.0)
    reader.join(timeout=2.0)

    assert read_was_blocked, "read escaped the session store write lock"
    assert observed == ["updated"]
