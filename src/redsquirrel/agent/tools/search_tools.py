"""Code search tools."""

from __future__ import annotations

from typing import Any

from redsquirrel.agent.tools.base import ToolContext, tool_step


@tool_step("search_symbols")
def search_symbols(ctx: ToolContext, query: str, limit: int = 20) -> list[dict[str, Any]]:
    """Full-text search over class and function names and signatures."""
    out = []
    for symbol, score in ctx.search.symbols_matching(ctx.repo_id, query, limit):
        sf = ctx.files.get(symbol.file_id)
        out.append({
            "qualified_name": symbol.qualified_name, "kind": symbol.kind.value,
            "rel_path": sf.rel_path if sf else None,
            "start_line": symbol.start_line, "end_line": symbol.end_line,
            "signature": symbol.signature, "score": round(score, 3),
        })
    return out


@tool_step("find_symbol")
def find_symbol(ctx: ToolContext, name: str) -> list[dict[str, Any]]:
    """Exact lookup by qualified or simple name. Use when the user named a
    specific class or function rather than describing one."""
    out = []
    for symbol in ctx.search.exact_symbol(ctx.repo_id, name):
        sf = ctx.files.get(symbol.file_id)
        out.append({
            "qualified_name": symbol.qualified_name, "kind": symbol.kind.value,
            "rel_path": sf.rel_path if sf else None,
            "start_line": symbol.start_line, "end_line": symbol.end_line,
            "signature": symbol.signature,
        })
    return out


@tool_step("search_text")
def search_text(ctx: ToolContext, needle: str, limit: int = 30) -> list[dict[str, Any]]:
    """Literal text search across indexed files, for strings, macros and
    comments that are not symbols."""
    return [
        {"rel_path": h.rel_path, "line": h.line, "text": h.text}
        for h in ctx.search.text(ctx.repo_id, ctx.root, needle, limit)
    ]
