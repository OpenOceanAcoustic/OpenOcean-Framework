from functools import wraps
from threading import Lock, RLock


class SessionTransactions:
    """Own session serialization, shared by authoring and run coordination."""
    def __init__(self):
        self._guard = Lock()
        self._locks = {}

    def acquire(self, session_id):
        with self._guard:
            return self._locks.setdefault(session_id, RLock())


def session_transaction(method):
    @wraps(method)
    def serialized(self, session_id=None, *args, **kwargs):
        with self.transactions.acquire(session_id):
            return method(self, session_id, *args, **kwargs)
    return serialized
