"""Progress events for a streaming run.

Deliberately free of every third-party import. The queue-to-NDJSON path is the
part most likely to fail in a way that shows up only as a UI that sits there
forever, so it has to be testable on a machine with nothing installed - which
this project's development machine frequently is.

Wire format is newline-delimited JSON: one event, one line, one ``json.dumps``.
That matters because the model's output is full of newlines, and ``json.dumps``
escapes them - so a line break inside an answer can never be mistaken for a
record boundary. Server-sent events would work too, but NDJSON is trivial to
parse from C++ with no library, and this stream has exactly one consumer.
"""

from __future__ import annotations

import json
import queue
from collections.abc import Iterator
from typing import Any

# Event types on the wire. Consumers must ignore types they do not know: adding
# a new one should never require a client update.
START = "start"
STAGE = "stage"
TOKEN = "token"
PING = "ping"
DONE = "done"
ERROR = "error"

_SENTINEL = object()

#: Emitted when nothing has happened for this long. A cold model can take twenty
#: seconds to produce its first token, which is long enough for an HTTP client's
#: read timeout to fire and kill a perfectly healthy request.
HEARTBEAT_SECONDS = 5.0


class EventStream:
    """A bounded channel between a graph run and the HTTP response.

    The graph runs on a worker thread and calls :meth:`emit`; the request thread
    drains it with :meth:`drain`. Bounded on purpose: an unbounded queue turns a
    client that has stopped reading into a slow memory leak, and blocking the
    producer is the honest response to a consumer that cannot keep up.
    """

    def __init__(self, maxsize: int = 512) -> None:
        self._q: queue.Queue[Any] = queue.Queue(maxsize=maxsize)
        self._closed = False
        self.dropped = 0

    def emit(self, event: dict[str, Any]) -> None:
        """Never blocks, never raises.

        A client that has stopped reading - the window was closed mid-answer -
        must not be able to wedge the thread running the graph, because that
        thread still has to finish the run and write the answer to the database.
        So a full queue drops the event and counts it. Dropped tokens are
        recoverable: the terminal event carries the finished answer, and the UI
        replaces whatever it streamed with that text.
        """
        if self._closed:
            return
        try:
            self._q.put_nowait(event)
        except queue.Full:
            self.dropped += 1

    def close(self) -> None:
        """Called from the producer thread when the run is over, successfully or
        not. Always call it from a ``finally``: a stream that is never closed
        leaves the request hanging until the client gives up."""
        self._closed = True
        self._q.put(_SENTINEL)

    def drain(self, heartbeat: float | None = HEARTBEAT_SECONDS) -> Iterator[dict[str, Any]]:
        """Yield events until the producer closes the stream.

        With ``heartbeat`` set, a ``ping`` is yielded whenever the producer has
        been silent for that long, so the connection keeps showing signs of life
        during the wait for the first token.
        """
        while True:
            if heartbeat is None:
                item = self._q.get()
            else:
                try:
                    item = self._q.get(timeout=heartbeat)
                except queue.Empty:
                    yield {"type": PING}
                    continue
            if item is _SENTINEL:
                return
            yield item


def to_ndjson(event: dict[str, Any]) -> str:
    """One event, one line.

    ``ensure_ascii=False`` keeps the payload small and readable; the transport is
    UTF-8 and loopback-only. The trailing newline is the record separator and is
    not optional.
    """
    return json.dumps(event, ensure_ascii=False, separators=(",", ":")) + "\n"


#: node id -> what to show a human while that node is running.
STAGE_LABELS = {
    # The supervisor tiers, named by the role they play rather than by the
    # function that implements them. "worker" is an implementation detail;
    # "Code worker" is what a person watching a 24-second pause needs to read to
    # know the tool is doing something and roughly what.
    "supervisor":   "Planner - breaking the question into subtasks",
    "ast_pruner":   "Reading the index - no model, no tokens",
    "worker":       "Code worker - analysing",
    "verifier":     "Checking the answer against the context it was given",
    "synthesizer":  "Composing the answer",
    "classify_intent": "Reading the question",
    "seed_search": "Searching the index",
    "query_graph": "Following the graph",
    "build_context": "Selecting context",
    "answer": "Generating",
    "propose_change": "Drafting a change",
    "await_approval": "Waiting for your decision",
    "apply_change": "Applying the change",
    "finalize": "Finishing",
    "tool_loop": "Looking into the code",
    "plan": "Planning the change",
    "await_plan": "Waiting for your decision on the plan",
    "step": "Building step",
}


def stage_event(node: str, detail: str = "") -> dict[str, Any]:
    """A stage line for the UI.

    `detail` carries what this particular pass is working on - which subtask,
    which symbol, which attempt. On a CPU box the worker can sit for twenty
    seconds; a static label makes that look like a hang, and "2 of 4: explain
    Scheduler::submit" makes it look like progress.
    """
    label = STAGE_LABELS.get(node, node)
    return {"type": STAGE, "node": node,
            "label": f"{label}  -  {detail}" if detail else label}
