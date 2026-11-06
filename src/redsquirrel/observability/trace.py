"""Trace recording.

Step 13 of the build order is "retrieval/tool observability", but the recorder
is written early and threaded through from the start: retrofitting observability
into an agent is how you end up with an agent nobody can debug.

Every node and every tool call records name, arguments, result summary and
duration. The UI reads this to show which files and graph entities produced an
answer - which is a stated V1 requirement, not a debugging luxury.
"""

from __future__ import annotations

import json
import time
import uuid
from dataclasses import dataclass, field
from typing import Any

from redsquirrel.logging import get_logger

log = get_logger(__name__)

MAX_FIELD_CHARS = 4000
"""Trace payloads are truncated. A full context bundle is large, and the trace
is for understanding what happened, not for replaying it byte-for-byte."""


def _summarise(value: Any) -> str:
    try:
        text = json.dumps(value, default=str)
    except (TypeError, ValueError):
        text = repr(value)
    return text[:MAX_FIELD_CHARS] + ("... [truncated]" if len(text) > MAX_FIELD_CHARS else "")


@dataclass(slots=True)
class TraceStep:
    id: str
    seq: int
    kind: str  # 'node' | 'tool' | 'llm'
    name: str
    started_at: float
    duration_ms: int | None = None
    input_summary: str | None = None
    output_summary: str | None = None
    error: str | None = None


@dataclass(slots=True)
class Trace:
    id: str
    conversation_id: str | None = None
    repo_id: str | None = None
    question: str = ""
    intent: str | None = None
    context_tokens: int = 0
    status: str = "running"
    error: str | None = None
    model_provenance: dict[str, Any] = field(default_factory=dict)
    started_at: float = field(default_factory=time.time)
    steps: list[TraceStep] = field(default_factory=list)

    @property
    def duration_ms(self) -> int:
        return int((time.time() - self.started_at) * 1000)


REDACTED = "[not stored: privacy.store_trace_payloads is off]"


class TraceRecorder:
    """Collects one trace. Passed through LangGraph state so every node can add
    to the same record without a global.

    ``store_payloads`` decides whether tool inputs and outputs are kept. They
    contain source excerpts, so the default is not to keep them: the panel needs
    to show which tools ran, how long they took and what failed, and none of
    that requires retaining the code they handled.
    """

    def __init__(self, conversation_id: str | None = None, repo_id: str | None = None,
                 question: str = "", store_payloads: bool = False,
                 model_provenance: dict[str, Any] | None = None) -> None:
        self.trace = Trace(
            id=uuid.uuid4().hex, conversation_id=conversation_id,
            repo_id=repo_id, question=question,
            model_provenance=model_provenance or {},
        )
        self._seq = 0
        self._store_payloads = store_payloads

    def step(self, kind: str, name: str, inputs: Any = None) -> "_StepContext":
        self._seq += 1
        summary: str | None = None
        if inputs is not None:
            summary = _summarise(inputs) if self._store_payloads else REDACTED
        step = TraceStep(
            id=uuid.uuid4().hex, seq=self._seq, kind=kind, name=name,
            started_at=time.time(), input_summary=summary,
        )
        self.trace.steps.append(step)
        return _StepContext(step, self._store_payloads)

    def finish(self, status: str = "ok", error: str | None = None) -> Trace:
        self.trace.status = status
        self.trace.error = error
        return self.trace


class _StepContext:
    def __init__(self, step: TraceStep, store_payloads: bool = False) -> None:
        self.step = step
        self._store_payloads = store_payloads
        self._t0 = time.perf_counter()

    def __enter__(self) -> "_StepContext":
        return self

    def __exit__(self, exc_type, exc, tb) -> bool:  # type: ignore[no-untyped-def]
        self.step.duration_ms = int((time.perf_counter() - self._t0) * 1000)
        if exc is not None:
            self.step.error = f"{exc_type.__name__}: {exc}"
        return False

    def result(self, value: Any) -> Any:
        # The value is always returned unchanged; only what gets *recorded*
        # depends on the setting.
        self.step.output_summary = _summarise(value) if self._store_payloads else REDACTED
        return value
