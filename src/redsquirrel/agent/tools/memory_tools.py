"""Memory tools. Reading is a normal read tool; writing is offered to the model
only when the user explicitly asked for something to be remembered."""

from __future__ import annotations

from typing import Any

from redsquirrel.agent.tools.base import ToolContext, tool_step


@tool_step("recall")
def recall(ctx: ToolContext, query: str = "", limit: int = 20) -> list[dict[str, Any]]:
    if ctx.memory is None:
        return []
    return [{"kind": e.kind, "scope": e.scope, "content": e.content, "about": e.source_path,
             "stale": e.stale, "written": e.created_at}
            for e in ctx.memory.recall(str(ctx.repo_id), query, limit)]


@tool_step("remember")
def remember(ctx: ToolContext, content: str, kind: str = "note", scope: str = "repository",
             source_path: str | None = None) -> dict[str, Any]:
    if ctx.memory is None:
        raise ValueError("memory is not available in this session")
    if scope not in ("repository", "user"):
        raise ValueError("scope must be 'repository' or 'user'")
    source_hash = None
    if source_path:
        source = ctx.files.get_by_path(ctx.repo_id, source_path)
        if source is None:
            raise ValueError(f"{source_path} is not an indexed file")
        source_hash = source.sha256
    entry = ctx.memory.add(scope, kind, content, repo_id=str(ctx.repo_id),
                           source_path=source_path, source_hash=source_hash)
    return {"remembered": entry, "scope": scope, "kind": kind}
