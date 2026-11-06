"""Knowledge graph tools.

Every function maps to a named, parameterised statement listed in
``graph.base.QUERY_NAMES``.
The agent selects a query by name and supplies parameters; it never supplies
SQL. That is the whole security model for graph access, and it means a prompt
injection in a source comment cannot become a graph mutation.
"""

from __future__ import annotations

from typing import Any

from redsquirrel.agent.tools.base import ToolContext, tool_step


@tool_step("callers_of")
def callers_of(ctx: ToolContext, qualified_name: str, limit: int = 25) -> list[dict[str, Any]]:
    """Functions that call the named function. Results below the configured
    confidence threshold are excluded; ``resolution`` names the rule that
    produced each edge."""
    return ctx.graph.callers_of(ctx.repo_id, qualified_name, limit)


@tool_step("callees_of")
def callees_of(ctx: ToolContext, qualified_name: str, limit: int = 25) -> list[dict[str, Any]]:
    """Functions the named function calls."""
    return ctx.graph.callees_of(ctx.repo_id, qualified_name, limit)


@tool_step("class_hierarchy")
def class_hierarchy(ctx: ToolContext, qualified_name: str, limit: int = 25) -> dict[str, Any]:
    """Base classes and derived classes of a class."""
    return {
        "ancestors": ctx.graph.run("class_ancestors", repo_id=ctx.repo_id,
                                   qualified_name=qualified_name, limit=limit),
        "descendants": ctx.graph.run("class_descendants", repo_id=ctx.repo_id,
                                     qualified_name=qualified_name, limit=limit),
        "methods": ctx.graph.run("class_methods", repo_id=ctx.repo_id,
                                 qualified_name=qualified_name, limit=limit),
    }


@tool_step("include_graph")
def include_graph(ctx: ToolContext, rel_path: str, limit: int = 40) -> dict[str, Any]:
    """What a file includes and what includes it."""
    return {
        "includes": ctx.graph.run("includes_of", repo_id=ctx.repo_id, rel_path=rel_path, limit=limit),
        "included_by": ctx.graph.run("included_by", repo_id=ctx.repo_id, rel_path=rel_path, limit=limit),
    }


@tool_step("impact_of_file")
def impact_of_file(ctx: ToolContext, rel_path: str, limit: int = 40) -> dict[str, Any]:
    """What a change to this file could affect: dependent files and external
    callers. This is the tool behind 'what breaks if I change this'."""
    rows = ctx.graph.run("impact_of_file", repo_id=ctx.repo_id, rel_path=rel_path, limit=limit)
    return rows[0] if rows else {"dependent_files": [], "external_callers": []}


@tool_step("repo_overview")
def repo_overview(ctx: ToolContext) -> dict[str, Any]:
    """The atlas from the last index run: modules, hotspots, hierarchies, entry points."""
    from redsquirrel.graph.atlas import load_atlas

    return load_atlas(ctx.files.db, str(ctx.repo_id)) or {"note": "not built yet; index the repository"}
