"""The tool registry: one table of the read-only tools.

The deterministic flow calls the plain functions directly. This table serves
the model-driven path - a loop that lets the model pick a tool - and the
tool listing the UI shows. Both views wrap the same implementations, so
there is exactly one set of rules.
"""

from __future__ import annotations

from collections.abc import Callable
from typing import Any

from redsquirrel.agent.tools import graph_tools, repo_tools, search_tools
from redsquirrel.agent.tools.base import ToolContext

READ_ONLY_TOOLS: dict[str, Callable[..., Any]] = {
    "list_files": repo_tools.list_files,
    "read_file": repo_tools.read_file,
    "file_outline": repo_tools.file_outline,
    "repo_stats": repo_tools.repo_stats,
    "search_symbols": search_tools.search_symbols,
    "find_symbol": search_tools.find_symbol,
    "search_text": search_tools.search_text,
    "callers_of": graph_tools.callers_of,
    "callees_of": graph_tools.callees_of,
    "class_hierarchy": graph_tools.class_hierarchy,
    "include_graph": graph_tools.include_graph,
    "impact_of_file": graph_tools.impact_of_file,
}


def bind_tools(ctx: ToolContext) -> dict[str, Callable[..., Any]]:
    """The read-only tools with their context bound, ready to call by name."""
    import functools

    def bind(fn: Callable[..., Any]) -> Callable[..., Any]:
        @functools.wraps(fn)
        def bound(**kwargs: Any) -> Any:
            return fn(ctx, **kwargs)
        return bound

    return {name: bind(fn) for name, fn in READ_ONLY_TOOLS.items()}
