"""Business state is independent of transport health and reconciliation ownership."""
from enum import StrEnum


class ConnectionState(StrEnum):
    HEALTHY = "healthy"
    UNAVAILABLE = "unavailable"


class ReconciliationState(StrEnum):
    NONE = "none"
    REQUIRED = "required"
    IN_PROGRESS = "in_progress"
    RESOLVED = "resolved"
    MANUAL_REQUIRED = "manual_required"


UNRESOLVED = frozenset({ReconciliationState.REQUIRED, ReconciliationState.IN_PROGRESS,
                        ReconciliationState.MANUAL_REQUIRED})
BUSINESS_STATES = frozenset({"queued", "running", "pausing", "paused", "completed",
                             "completed_with_recovery", "failed", "cancelled"})
TERMINAL_STATES = frozenset({"completed", "completed_with_recovery", "failed", "cancelled"})
