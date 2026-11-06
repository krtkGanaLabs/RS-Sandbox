"""LangGraph checkpointing.

Required, not optional, because the change-approval step is a real ``interrupt``:
the graph suspends mid-run and the process may run other work (or restart)
before the user clicks approve. Without a durable checkpointer the pending run
would evaporate and "revise this proposal" would have to re-run from the
original question.

Its own database file, separate from ``cairn.db``: LangGraph owns that schema and
its migrations should not be entangled with the application's.
"""

from __future__ import annotations

from contextlib import AbstractContextManager
from pathlib import Path
from typing import Any

from cairn.logging import get_logger

log = get_logger(__name__)


def build_checkpointer(path: Path) -> Any:
    """Return a LangGraph SqliteSaver bound to ``path``.

    Imported lazily so the rest of the package can be imported (and unit
    tested) without the checkpoint extra installed.
    """
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        from langgraph.checkpoint.sqlite import SqliteSaver
    except ImportError as exc:  # pragma: no cover
        raise ImportError(
            "langgraph-checkpoint-sqlite is required for the approval interrupt. "
            "Install it, or run with an in-memory saver for read-only questions."
        ) from exc

    import sqlite3

    conn = sqlite3.connect(str(path), check_same_thread=False)
    saver = SqliteSaver(conn)
    saver.setup()
    return saver


def purge_thread(path: Path, thread_id: str) -> int:
    """Delete one conversation's suspended agent state.

    Checkpointed state contains the retrieved source excerpts, so it should not
    outlive the run that needed it. A run genuinely awaiting a change decision
    keeps its checkpoint; anything finished does not.

    Written as SQL against the checkpointer's own tables rather than through the
    saver API, because the delete-a-thread method is not present in every
    LangGraph version and losing the purge silently would be worse than a
    slightly implementation-coupled query. Unknown schema is skipped, not
    guessed at.
    """
    if not path.exists():
        return 0
    import sqlite3

    removed = 0
    try:
        conn = sqlite3.connect(str(path))
        try:
            tables = {r[0] for r in conn.execute(
                "SELECT name FROM sqlite_master WHERE type='table'")}
            for table in ("checkpoints", "writes", "checkpoint_writes", "checkpoint_blobs"):
                if table not in tables:
                    continue
                cols = {r[1] for r in conn.execute(f"PRAGMA table_info({table})")}
                if "thread_id" not in cols:
                    continue
                cur = conn.execute(f"DELETE FROM {table} WHERE thread_id = ?", (thread_id,))
                removed += cur.rowcount if cur.rowcount and cur.rowcount > 0 else 0
            conn.commit()
        finally:
            conn.close()
    except Exception as exc:  # never let housekeeping break an answer
        log.warning("could not purge checkpoint thread %s: %s", thread_id, exc)
    return removed


def build_memory_checkpointer() -> Any:
    """In-process fallback. Fine for read-only question flows; loses pending
    approvals on restart."""
    from langgraph.checkpoint.memory import MemorySaver

    return MemorySaver()
