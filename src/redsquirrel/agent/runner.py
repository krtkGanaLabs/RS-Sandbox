"""A small, explicit state machine for agent workflows.

Nodes are plain functions ``state -> partial update``; edges are either a fixed
next node or a router ``state -> key`` with a key-to-node table. That is the
whole model - no framework, no hidden scheduler - so the flow of a run can be
read straight off the wiring in one place.

Human-in-the-loop: a node calls :func:`interrupt` with a payload. The run stops,
its state and the interrupted node are saved to a :class:`CheckpointStore`, and
the caller gets the state back with ``"__interrupt__": [payload]``. Invoking
again with :class:`Resume` re-runs that node, and this time ``interrupt``
returns the resume value instead of stopping. A suspended run therefore survives
a restart: the checkpoint is on disk, not in a stack frame.
"""

from __future__ import annotations

import contextvars
import json
import sqlite3
import threading
import time
from collections.abc import Callable, Mapping
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from redsquirrel.domain.records import to_plain

END = "__end__"
INTERRUPT_KEY = "__interrupt__"
PENDING_KEY = "__pending__"   # the interrupt payload, kept with the checkpoint so the UI can show it again

Node = Callable[[dict[str, Any]], Mapping[str, Any] | None]
Router = Callable[[dict[str, Any]], str]

_resume_value: contextvars.ContextVar[Any] = contextvars.ContextVar("cairn_resume")
_NO_RESUME = object()


class Interrupted(Exception):
    """Raised inside a node by :func:`interrupt`; caught by the runner."""

    def __init__(self, payload: Any) -> None:
        super().__init__("run suspended for human input")
        self.payload = payload


class StepLimitExceeded(RuntimeError):
    """The run took more steps than allowed - almost always a routing loop."""


class RunCancelled(RuntimeError):
    """The person stopped the run; nothing is kept for resuming."""


@dataclass(frozen=True)
class Resume:
    """Pass to :meth:`StateMachine.invoke` to continue a suspended run."""

    value: Any


def interrupt(payload: Any) -> Any:
    """Suspend the run for human input; on resume, return the human's answer."""
    value = _resume_value.get(_NO_RESUME)
    if value is _NO_RESUME:
        raise Interrupted(payload)
    _resume_value.set(_NO_RESUME)  # one answer per interrupt
    return value


# ---------------------------------------------------------------- checkpoints
class CheckpointStore:
    """Where a suspended run waits. Keyed by thread id (one per conversation)."""

    def save(self, thread_id: str, node: str, state: dict[str, Any]) -> None: ...
    def load(self, thread_id: str) -> tuple[str, dict[str, Any]] | None: ...
    def delete(self, thread_id: str) -> int: ...


class MemoryCheckpointStore(CheckpointStore):
    def __init__(self) -> None:
        self._items: dict[str, tuple[str, str]] = {}

    def save(self, thread_id: str, node: str, state: dict[str, Any]) -> None:
        self._items[thread_id] = (node, json.dumps(state, default=to_plain))

    def load(self, thread_id: str) -> tuple[str, dict[str, Any]] | None:
        item = self._items.get(thread_id)
        return (item[0], json.loads(item[1])) if item else None

    def delete(self, thread_id: str) -> int:
        return 1 if self._items.pop(thread_id, None) else 0


class SqliteCheckpointStore(CheckpointStore):
    """One row per suspended thread, in its own file next to the app database."""

    def __init__(self, path: Path) -> None:
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.Lock()
        with self._connect() as conn:
            conn.execute("""CREATE TABLE IF NOT EXISTS checkpoints (
                thread_id TEXT PRIMARY KEY, node TEXT NOT NULL,
                state TEXT NOT NULL, updated_at REAL NOT NULL)""")

    def _connect(self) -> sqlite3.Connection:
        return sqlite3.connect(self.path, timeout=10)

    def save(self, thread_id: str, node: str, state: dict[str, Any]) -> None:
        blob = json.dumps(state, default=to_plain)
        with self._lock, self._connect() as conn:
            conn.execute("INSERT OR REPLACE INTO checkpoints VALUES (?, ?, ?, ?)",
                         (thread_id, node, blob, time.time()))

    def load(self, thread_id: str) -> tuple[str, dict[str, Any]] | None:
        with self._lock, self._connect() as conn:
            row = conn.execute("SELECT node, state FROM checkpoints WHERE thread_id = ?",
                               (thread_id,)).fetchone()
        return (row[0], json.loads(row[1])) if row else None

    def delete(self, thread_id: str) -> int:
        with self._lock, self._connect() as conn:
            return conn.execute("DELETE FROM checkpoints WHERE thread_id = ?",
                                (thread_id,)).rowcount


# ---------------------------------------------------------------- the machine
class StateMachine:
    def __init__(self, start: str, checkpoints: CheckpointStore | None = None) -> None:
        self.start = start
        self.checkpoints = checkpoints or MemoryCheckpointStore()
        self._nodes: dict[str, Node] = {}
        self._edges: dict[str, str | tuple[Router, Mapping[str, str]]] = {}

    # wiring
    def node(self, name: str, fn: Node) -> "StateMachine":
        self._nodes[name] = fn
        return self

    def edge(self, source: str, target: str) -> "StateMachine":
        self._edges[source] = target
        return self

    def route(self, source: str, router: Router, targets: Mapping[str, str]) -> "StateMachine":
        self._edges[source] = (router, dict(targets))
        return self

    def validate(self) -> "StateMachine":
        """Fail at wiring time, not halfway through a run."""
        known = set(self._nodes) | {END}
        problems = [] if self.start in self._nodes else [f"start node {self.start!r} missing"]
        for source, edge in self._edges.items():
            targets = [edge] if isinstance(edge, str) else list(edge[1].values())
            problems += [f"{source} -> {t!r} is not a node" for t in targets if t not in known]
        problems += [f"node {n!r} has no outgoing edge" for n in self._nodes if n not in self._edges]
        if problems:
            raise ValueError("invalid state machine: " + "; ".join(problems))
        return self

    # running
    def invoke(self, payload: Mapping[str, Any] | Resume, *, thread_id: str,
               max_steps: int = 50, cancel: Any = None) -> dict[str, Any]:
        if isinstance(payload, Resume):
            saved = self.checkpoints.load(thread_id)
            if saved is None:
                raise KeyError(f"no suspended run for {thread_id}")
            node, state = saved
            state = {key: value for key, value in state.items() if key != PENDING_KEY}
            token = _resume_value.set(payload.value)
        else:
            node, state = self.start, dict(payload)
            token = _resume_value.set(_NO_RESUME)
        try:
            for _ in range(max_steps):
                if cancel is not None and cancel.cancelled:
                    self.checkpoints.delete(thread_id)
                    raise RunCancelled(thread_id)
                try:
                    update = self._nodes[node](state)
                except Interrupted as stop:
                    self.checkpoints.save(thread_id, node, {**state, PENDING_KEY: stop.payload})
                    return {**state, INTERRUPT_KEY: [stop.payload]}
                if update:
                    state.update(update)
                node = self._next(node, state)
                if node == END:
                    self.checkpoints.delete(thread_id)
                    return state
            raise StepLimitExceeded(f"{thread_id}: more than {max_steps} steps (last node {node})")
        finally:
            _resume_value.reset(token)

    def _next(self, node: str, state: dict[str, Any]) -> str:
        edge = self._edges[node]
        if isinstance(edge, str):
            return edge
        router, targets = edge
        key = router(state)
        if key not in targets:
            raise ValueError(f"router after {node!r} returned {key!r}; expected one of {sorted(targets)}")
        return targets[key]
