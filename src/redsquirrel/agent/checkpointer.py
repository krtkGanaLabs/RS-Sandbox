"""Durable storage for runs suspended at the approval step.

Required, not optional: the change-approval step genuinely suspends the run,
and the user may close the application before deciding. The checkpoint lives
in its own SQLite file next to the app database.
"""

from __future__ import annotations

from pathlib import Path

from redsquirrel.agent.runner import MemoryCheckpointStore, SqliteCheckpointStore
from redsquirrel.logging import get_logger

log = get_logger(__name__)


def build_checkpointer(path: Path) -> SqliteCheckpointStore:
    return SqliteCheckpointStore(path)


def build_memory_checkpointer() -> MemoryCheckpointStore:
    """For tests: same contract, nothing on disk."""
    return MemoryCheckpointStore()


def purge_thread(path: Path, thread_id: str) -> int:
    """Delete a finished conversation's suspended state. Never raises."""
    try:
        return SqliteCheckpointStore(path).delete(thread_id)
    except Exception as exc:  # noqa: BLE001 - housekeeping must not fail a run
        log.warning("could not purge checkpoint thread %s: %s", thread_id, exc)
        return 0
