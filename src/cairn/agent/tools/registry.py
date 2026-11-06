"""LangChain tool wrappers.

The deterministic V1 flow calls the plain functions directly. This module exists
for the model-driven path - a node that lets the model pick a tool - and for
the tool-listing the UI shows. Both views wrap the same implementations, so
there is exactly one set of rules.
"""

from __future__ import annotations

from collections.abc import Callable
from typing import Any

from typing import TYPE_CHECKING

from cairn.agent.tools import graph_tools, repo_tools, search_tools
from cairn.agent.tools.base import ToolContext

if TYPE_CHECKING:  # pragma: no cover
    from langchain_core.tools import StructuredTool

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


def build_langchain_tools(ctx: ToolContext) -> list["StructuredTool"]:
    """Bind a ToolContext into LangChain tools.

    The context is captured in a closure rather than passed as a tool argument,
    so the model cannot choose which repository or root path a tool operates on.

    langchain-core is an optional extra, imported here rather than at module
    scope: the deterministic V1 workflow never reaches this function, and
    leaving the package out keeps LangChain's hosted tracing client out of the
    dependency tree entirely. Install with `pip install -e ".[langchain-tools]"`
    if the model-driven path is ever enabled.
    """
    from langchain_core.tools import StructuredTool

    tools: list[StructuredTool] = []
    for name, fn in READ_ONLY_TOOLS.items():
        tools.append(
            StructuredTool.from_function(
                func=_bind(fn, ctx),
                name=name,
                description=(fn.__doc__ or name).strip(),
            )
        )
    return tools


def _bind(fn: Callable[..., Any], ctx: ToolContext) -> Callable[..., Any]:
    import functools

    @functools.wraps(fn)
    def bound(**kwargs: Any) -> Any:
        return fn(ctx, **kwargs)

    return bound
