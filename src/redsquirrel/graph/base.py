"""Backend-neutral graph contract.

One implementation satisfies this today, backed by SQLite. The protocol is
kept because it is what made replacing the original graph-database backend a
contained change: nothing above ``redsquirrel.graph`` knows what the storage is, since
the agent selects a query by name from ``QUERY_NAMES`` and supplies parameters.

That indirection was originally a security boundary: an LLM-chosen argument can
never become a database mutation because the query text is fixed. It turns out
to double as a swap seam, which is why replacing the storage engine touches no
layer above this one.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Protocol, runtime_checkable

QUERY_NAMES: tuple[str, ...] = (
    "callers_of",
    "callees_of",
    "call_hierarchy_in",
    "call_hierarchy_out",
    "class_ancestors",
    "class_descendants",
    "class_methods",
    "file_symbols",
    "included_by",
    "includes_of",
    "neighbourhood",
    "impact_of_file",
    "repo_stats",
)

MAX_CALL_DEPTH = 4
"""How far a call hierarchy walks. Four levels is what a person can read; the
edge count grows roughly geometrically, and an unbounded walk on a real
codebase returns the whole program."""

MAX_INHERIT_DEPTH = 5
"""Class hierarchies are shallow; 5 covers anything sane and bounds the walk."""

MAX_INCLUDE_DEPTH = 3
"""Include closures fan out fast. 3 is enough to answer 'what depends on this'
without walking the entire tree."""


@dataclass(slots=True)
class WriteCounts:
    """How much a write actually changed. Backend-neutral so the indexing
    pipeline never needs to know which store it is talking to."""

    nodes: int = 0
    edges: int = 0


@runtime_checkable
class GraphReader(Protocol):
    def run(self, name: str, **params: Any) -> list[dict[str, Any]]: ...
    def callers_of(self, repo_id: str, qualified_name: str, limit: int = 25) -> list[dict[str, Any]]: ...
    def callees_of(self, repo_id: str, qualified_name: str, limit: int = 25) -> list[dict[str, Any]]: ...
    def neighbourhood(self, repo_id: str, qualified_name: str, limit: int = 30) -> list[dict[str, Any]]: ...
    def stats(self, repo_id: str) -> dict[str, int]: ...


@runtime_checkable
class GraphMutator(Protocol):
    def write_nodes(
        self,
        files: list[dict[str, Any]],
        classes: list[dict[str, Any]],
        functions: list[dict[str, Any]],
        method_links: list[dict[str, Any]],
    ) -> Any: ...
    def write_edges(
        self,
        calls: list[dict[str, Any]],
        inherits: list[dict[str, Any]],
        includes: list[dict[str, Any]],
    ) -> Any: ...
    def drop_file(self, file_key: str) -> None: ...
    def drop_repository(self, repo_id: str) -> None: ...
