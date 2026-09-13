from contextlib import contextmanager
from functools import wraps
from threading import Lock, RLock


class SessionTransactions:
    """Own locks only while a caller holds or waits for a session transaction."""
    def __init__(self):
        self._guard = Lock()
        self._locks = {}

    @contextmanager
    def acquire(self, session_id):
        with self._guard:
            entry = self._locks.setdefault(session_id, [RLock(), 0])
            entry[1] += 1
        try:
            with entry[0]:
                yield
        finally:
            with self._guard:
                entry[1] -= 1
                if entry[1] == 0:
                    del self._locks[session_id]


def session_transaction(method):
    @wraps(method)
    def serialized(self, session_id=None, *args, **kwargs):
        with self.transactions.acquire(session_id):
            return method(self, session_id, *args, **kwargs)
    return serialized


def run_transaction(method):
    @wraps(method)
    def serialized(self, run_id, *args, **kwargs):
        run = self.store.get_run(run_id)
        with self.transactions.acquire(run.session_id):
            return method(self, run_id, *args, **kwargs)
    return serialized
