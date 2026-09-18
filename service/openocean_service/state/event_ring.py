from __future__ import annotations

from collections import deque
from dataclasses import dataclass
from threading import Lock


@dataclass
class ServiceEvent:
    sequence: int
    run_id: str
    type: str
    message: str


class EventRing:
    def __init__(self, capacity: int = 4096) -> None:
        self._capacity = max(1, capacity)
        self._events: deque[ServiceEvent] = deque(maxlen=self._capacity)
        self._next = 1
        self._dropped = 0
        self._lock = Lock()

    def push(self, run_id: str, event_type: str, message: str) -> ServiceEvent:
        with self._lock:
            if len(self._events) == self._capacity:
                self._dropped += 1
            event = ServiceEvent(
                sequence=self._next,
                run_id=run_id,
                type=event_type,
                message=message,
            )
            self._next += 1
            self._events.append(event)
            return event

    def since(self, run_id: str, sequence: int, limit: int = 500) -> dict:
        with self._lock:
            events = [
                event
                for event in self._events
                if event.run_id == run_id and event.sequence > sequence
            ][:min(1000, max(1, limit))]
            cursor = events[-1].sequence if events else sequence
            last = max((event.sequence for event in self._events if event.run_id == run_id),
                       default=sequence)
            return {
                "events": [event.__dict__ for event in events],
                "event_count": len(events),
                "dropped_count": self._dropped,
                "next_sequence": cursor,
                "exhausted": cursor >= last,
            }
