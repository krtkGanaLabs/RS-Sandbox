"""Repository and file inspection tools."""

from __future__ import annotations

from typing import Any

from redsquirrel.agent.tools.base import ToolContext, tool_step
from redsquirrel.errors import FileNotIndexed
from redsquirrel.ingest.scanner import decode_source
from redsquirrel.retrieval.slicer import safe_join

MAX_READ_LINES = 600


@tool_step("list_files")
def list_files(ctx: ToolContext, prefix: str = "", limit: int = 200) -> list[dict[str, Any]]:
    """List indexed files, optionally under a path prefix."""
    return [
        {"rel_path": f.rel_path, "language": f.language.value,
         "size_bytes": f.size_bytes, "parse_status": f.parse_status.value}
        for f in ctx.files.list(ctx.repo_id, prefix or None, limit)
    ]


@tool_step("read_file")
def read_file(
    ctx: ToolContext, rel_path: str, start_line: int = 1, end_line: int | None = None
) -> dict[str, Any]:
    """Read a line range from an indexed file.

    Refuses unindexed paths rather than reading arbitrary disk locations: the
    index is the allowlist, so a model cannot talk the tool into opening
    ``C:/Users/.../id_rsa``.
    """
    sf = ctx.files.get_by_path(ctx.repo_id, rel_path)
    if sf is None:
        raise FileNotIndexed(f"{rel_path!r} is not part of the indexed repository")
    path = safe_join(ctx.root, sf.rel_path)
    lines = decode_source(path.read_bytes()).splitlines()
    start = max(1, start_line)
    end = min(len(lines), end_line or start + MAX_READ_LINES - 1)
    end = min(end, start + MAX_READ_LINES - 1)
    body = lines[start - 1 : end]
    return {
        "rel_path": sf.rel_path,
        "start_line": start,
        "end_line": end,
        "total_lines": len(lines),
        "truncated": end < len(lines),
        "text": "\n".join(f"{start + i:>6} | {ln}" for i, ln in enumerate(body)),
    }


@tool_step("file_outline")
def file_outline(ctx: ToolContext, rel_path: str) -> list[dict[str, Any]]:
    """Symbols declared in a file, with line ranges.

    Far cheaper than reading the file, and usually enough to decide which part
    is worth reading. The deterministic flow calls this before read_file.
    """
    sf = ctx.files.get_by_path(ctx.repo_id, rel_path)
    if sf is None:
        raise FileNotIndexed(f"{rel_path!r} is not part of the indexed repository")
    return [
        {"kind": s.kind.value, "name": s.name, "qualified_name": s.qualified_name,
         "start_line": s.start_line, "end_line": s.end_line, "signature": s.signature}
        for s in ctx.symbols.for_file(sf.id)
    ]


@tool_step("repo_stats")
def repo_stats(ctx: ToolContext) -> dict[str, Any]:
    """Counts of indexed files, symbols and graph nodes."""
    return {
        "files": ctx.files.count(ctx.repo_id),
        "symbols": ctx.symbols.count(ctx.repo_id),
        "graph": ctx.graph.stats(ctx.repo_id),
    }
