"""The tool boundary.

Every capability the agent has is a function in this package. Nothing above this
layer touches the filesystem or the database directly. Two consequences that
V1 depends on:

* Path arguments are validated in one place, so a model-chosen path cannot
  escape the repository root.
* Every call is traced, so the UI can show exactly which tools produced an
  answer.

Tools are exposed twice from the same implementation: as plain callables for the
deterministic nodes, and through ``tools.registry`` for the model-driven
loop. Sharing the implementation is what keeps the boundary honest
- there is no "internal" bypass with different rules.
"""

from __future__ import annotations

import functools
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import Any, TypeVar

from redsquirrel.config import RetrievalSettings
from redsquirrel.domain.ids import RepoId
from redsquirrel.graph.sqlite_backend import SqliteGraphQueries
from redsquirrel.observability.trace import TraceRecorder
from redsquirrel.retrieval.search import CodeSearch
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

F = TypeVar("F", bound=Callable[..., Any])


@dataclass(slots=True)
class ToolContext:
    """Everything a tool is allowed to reach. Constructed per request.

    Scoped to one repository on purpose: a tool cannot read across repositories
    because the context it is handed does not name another one.
    """

    repo_id: RepoId
    root: Path
    files: FileDao
    symbols: SymbolDao
    search: CodeSearch
    graph: SqliteGraphQueries
    retrieval: RetrievalSettings
    recorder: TraceRecorder | None = None
    memory: Any = None
    """``MemoryDao`` for recall/remember, or None."""
    proposals: Any = None
    """``ProposalService`` when edit tools are allowed in this session, else None."""
    conversation_id: str | None = None


def tool_step(name: str) -> Callable[[F], F]:
    """Decorator recording a tool invocation on the active trace.

    Expects the wrapped function's first positional argument to be a
    ``ToolContext``.
    """

    def decorator(fn: F) -> F:
        @functools.wraps(fn)
        def wrapper(ctx: ToolContext, *args: Any, **kwargs: Any) -> Any:
            if ctx.recorder is None:
                return fn(ctx, *args, **kwargs)
            with ctx.recorder.step("tool", name, inputs={"args": args, "kwargs": kwargs}) as step:
                return step.result(fn(ctx, *args, **kwargs))

        return wrapper  # type: ignore[return-value]

    return decorator
