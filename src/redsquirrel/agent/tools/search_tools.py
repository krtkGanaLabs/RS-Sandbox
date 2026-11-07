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


@tool_step("grep_files")
def grep_files(ctx: ToolContext, pattern: str, paths: list[str] | None = None, context_lines: int = 2,
               max_matches: int = 30, ignore_case: bool = True) -> dict[str, Any]:
    """Regular-expression search in files, returning each match with a few lines around it.

    ``paths`` limits the search to those files (repository-relative); without it all indexed
    files are searched. Cheap on tokens: only the matching snippets come back.
    """
    import re
    import time

    flags = re.IGNORECASE if ignore_case else 0
    try:
        regex = re.compile(pattern, flags)
    except re.error:
        regex = re.compile(re.escape(pattern), flags)   # a plain search when the pattern is not valid
    context_lines = max(0, min(int(context_lines), 8))
    max_matches = max(1, min(int(max_matches), 100))
    root = ctx.root.resolve()
    if paths:
        candidates = [p.replace("\\", "/") for p in paths]
    else:
        candidates = [f.rel_path for f in ctx.files.list(ctx.repo_id, limit=20000)]

    matches: list[dict[str, Any]] = []
    scanned = 0
    deadline = time.monotonic() + 3.0
    truncated = False
    for rel_path in candidates:
        if len(matches) >= max_matches or time.monotonic() > deadline:
            truncated = True
            break
        path = (root / rel_path).resolve()
        if root not in path.parents or not path.is_file() or path.stat().st_size > 2_000_000:
            continue
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        scanned += 1
        for number, line in enumerate(lines, start=1):
            if not regex.search(line):
                continue
            first, last = max(1, number - context_lines), min(len(lines), number + context_lines)
            snippet = "\n".join(f"{'>' if n == number else ' '}{n:>6} | {lines[n - 1]}" for n in range(first, last + 1))
            matches.append({"rel_path": rel_path, "line": number, "snippet": snippet})
            if len(matches) >= max_matches:
                break
    return {"matches": matches, "files_searched": scanned, "truncated": truncated}
