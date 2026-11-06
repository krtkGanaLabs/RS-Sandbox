"""Find the symbols the question is about.

Runs before any graph query, because graph expansion needs somewhere to start.
Two sources, both lexical:

* Identifier-shaped words in the question (``SessionManager``, ``do_reconnect``)
  looked up exactly. These are high-signal: if the user typed a symbol name,
  that symbol is almost certainly the subject.
* FTS over the symbol table for everything else.
"""

from __future__ import annotations

import re
from collections.abc import Callable

from redsquirrel.agent.state import AgentDeps, AgentState
from redsquirrel.logging import get_logger

log = get_logger(__name__)

# CamelCase, snake_case with an underscore, or Qualified::Names - the shapes a
# C++ identifier takes when someone types one into a chat box.
_IDENTIFIER = re.compile(r"\b(?:[A-Za-z_][A-Za-z0-9_]*::)+[A-Za-z_][A-Za-z0-9_]*\b|"
                         r"\b[A-Z][a-z0-9]+(?:[A-Z][a-z0-9]*)+\b|"
                         r"\b[a-z][a-z0-9]*(?:_[a-z0-9]+)+\b")

MAX_SEEDS = 6


def make_seed_search(deps: AgentDeps) -> Callable[[AgentState], dict]:
    def seed_search(state: AgentState) -> dict:
        repo_id = state["repo_id"]
        question = state["question"]
        hits: list[dict] = []
        seeds: list[str] = []

        for candidate in dict.fromkeys(_IDENTIFIER.findall(question)):
            for symbol in deps.search.exact_symbol(repo_id, candidate):  # type: ignore[arg-type]
                sf = deps.files.get(symbol.file_id)
                hits.append({
                    "qualified_name": symbol.qualified_name, "kind": symbol.kind.value,
                    "rel_path": sf.rel_path if sf else None, "start_line": symbol.start_line,
                    "end_line": symbol.end_line, "score": 1.0, "symbol_id": symbol.id,
                })
                seeds.append(symbol.qualified_name)

        if len(hits) < MAX_SEEDS:
            for symbol, score in deps.search.symbols_matching(repo_id, question, limit=20):  # type: ignore[arg-type]
                if any(h["qualified_name"] == symbol.qualified_name for h in hits):
                    continue
                sf = deps.files.get(symbol.file_id)
                hits.append({
                    "qualified_name": symbol.qualified_name, "kind": symbol.kind.value,
                    "rel_path": sf.rel_path if sf else None, "start_line": symbol.start_line,
                    "end_line": symbol.end_line, "score": score, "symbol_id": symbol.id,
                })

        seeds.extend(h["qualified_name"] for h in hits[:MAX_SEEDS])
        log.debug("seeds: %s", seeds[:MAX_SEEDS])
        return {
            "symbol_hits": hits[:20],
            "seed_symbols": list(dict.fromkeys(seeds))[:MAX_SEEDS],
        }

    return seed_search
