"""Context found before the model is asked, so it rarely has to search first.

Local only: keyword search over the index, the call/include graph around the best
hits, the person's pins and the files this conversation already used, plus a short
repository overview. Kept inside a token budget; the model is told these are
candidates to verify with its tools.
"""

from __future__ import annotations

import dataclasses
from pathlib import Path
from typing import Any

from redsquirrel.domain.ids import RepoId
from redsquirrel.retrieval.context_builder import ContextBuilder, RetrievalInput, render_context

OVERVIEW_MODULES = 8


def _overview(deps: Any, repo_id: str) -> str:
    """A few lines on how the repository is laid out, from the atlas; empty before the first index."""
    from redsquirrel.graph.atlas import load_atlas

    db = getattr(deps.files, "db", None)
    atlas = load_atlas(db, repo_id) if db is not None else None
    if not atlas:
        return ""
    modules = sorted(atlas.get("modules", []), key=lambda m: -m.get("symbols", 0))[:OVERVIEW_MODULES]
    lines = ["Repository overview (largest modules): " +
             ", ".join(f"{m['name']} ({m.get('files', 0)} files)" for m in modules)]
    entries = atlas.get("entry_points", [])[:3]
    if entries:
        lines.append("Entry points: " + ", ".join(f"{e['name']} ({e['rel_path']})" for e in entries))
    return "\n".join(lines)


def build_seed(deps: Any, repo_id: str, root: str, question: str, pinned: list[str],
               working: list[str]) -> dict[str, Any]:
    """The starting context: ``text`` for the first message, ``files`` and ``tokens`` for the UI."""
    rid = RepoId(repo_id)
    budget = deps.settings.retrieval.seed_token_budget
    hits = deps.search.symbols_matching(rid, question, limit=8)
    graph_symbols, facts = [], []
    seeds = [symbol.qualified_name for symbol, _score in hits[:3]]
    if seeds:
        try:
            expansion = deps.expander.around_symbols(rid, seeds)
            facts = expansion.facts
            for qualified_name in expansion.neighbour_qnames[:4]:
                found = deps.symbols.by_qualified_name(rid, qualified_name)
                if found:
                    graph_symbols.append(found[0])
        except Exception:  # noqa: BLE001 - the graph is a bonus; search hits are enough
            pass

    settings = dataclasses.replace(deps.settings.retrieval, context_token_budget=budget,
                                   pinned_token_budget=budget // 2)
    builder = ContextBuilder(deps.files, deps.symbols, settings, deps.context_builder.tokenize)
    bundle = builder.build(RetrievalInput(repo_id=rid, root=Path(root), pinned_paths=list(pinned),
                                          symbol_hits=hits, graph_symbols=graph_symbols, facts=facts))
    overview = _overview(deps, repo_id)
    parts = ["## Starting context",
             "Found by a local search before you were asked. Use it to skip searching, "
             "but check anything you rely on with the tools."]
    if overview:
        parts.append(overview)
    if working:
        parts.append("Files this conversation already used: " + ", ".join(working))
    if bundle.chunks or bundle.facts:
        parts.append(render_context(bundle))
    files = [{"rel_path": chunk.rel_path, "start_line": chunk.start_line, "end_line": chunk.end_line,
              "source": chunk.source.value} for chunk in bundle.chunks]
    overview_tokens = len(deps.context_builder.tokenize(overview)) if overview else 0
    return {"text": "\n\n".join(parts), "files": files, "tokens": bundle.token_estimate + overview_tokens}
