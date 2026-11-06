"""Code search over the index.

Two paths, deliberately no vector store in V1:

* ``symbols`` - FTS5 over the symbol table. Fast, always available, and the
  right tool for the overwhelmingly common question shape ("where is X",
  "what calls Y").
* ``text`` - bounded literal scan of indexed files on disk. Used for strings,
  macros, comments and anything that is not a symbol.

Embeddings are a V2 decision, not a V1 omission: they add a model, an index to
keep in sync, and a second retrieval failure mode, in exchange for handling
paraphrased queries. Symbol search plus the graph covers most of what an
engineer asks about their own codebase, and shipping without embeddings keeps
step 14 honest about whether they are actually needed.
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path

from redsquirrel.domain.ids import RepoId
from redsquirrel.domain.models import Symbol
from redsquirrel.logging import get_logger
from redsquirrel.storage.fts import query_tokens, to_fts_query as to_fts_query
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

log = get_logger(__name__)

_CANDIDATE_FLOOR = 200


@dataclass(slots=True)
class TextHit:
    rel_path: str
    line: int
    text: str


class CodeSearch:
    def __init__(self, symbols: SymbolDao, files: FileDao) -> None:
        self.symbols = symbols
        self.files = files

    def symbols_matching(
        self, repo_id: RepoId, query: str, limit: int = 25
    ) -> list[tuple[Symbol, float]]:
        tokens = query_tokens(query)
        if not tokens:
            return []
        broad = " OR ".join(f'"{token}"*' for token in tokens)
        strict = " AND ".join(f'"{token}"*' for token in tokens)
        candidate_limit = max(_CANDIDATE_FLOOR, limit * 20)
        candidates: dict[str, tuple[Symbol, float]] = {}
        try:
            for fts in dict.fromkeys((strict, broad)):
                for symbol, score in self.symbols.search(repo_id, fts, candidate_limit):
                    previous = candidates.get(symbol.id)
                    if previous is None or score > previous[1]:
                        candidates[symbol.id] = (symbol, score)
        except Exception as exc:  # malformed MATCH despite sanitising
            log.warning("symbol search failed for %r: %s", query, exc)
            return []

        ranked = sorted(
            candidates.values(),
            key=lambda hit: self._relevance(hit[0], tokens, hit[1]),
            reverse=True,
        )[:limit]
        return [
            (symbol, self._relevance(symbol, tokens, score))
            for symbol, score in ranked
        ]

    @staticmethod
    def _relevance(symbol: Symbol, tokens: list[str], fts_score: float) -> float:
        """Promote exact symbol-path matches above generic prefix matches.

        FTS sees ``IMGUI_API`` as matching ``ImGui`` and therefore ranked many
        generic ``begin`` helpers above ``ImGui::Begin``. Structural scoring on
        the qualified name restores the intent while BM25 remains the tie-break.
        """
        parts = [part.lower() for part in re.findall(r"[A-Za-z0-9_]+", symbol.qualified_name)]
        exact_parts = sum(token in parts for token in set(tokens))
        prefix_parts = sum(
            any(part.startswith(token) for part in parts)
            for token in set(tokens)
            if token not in parts
        )
        matched_path = [token for token in tokens if token in parts]
        exact_path = bool(matched_path) and "::".join(matched_path) == symbol.qualified_name.lower()
        exact_name = symbol.name.lower() in tokens
        return (
            fts_score
            + 100.0 * exact_path
            + 50.0 * exact_name
            + 10.0 * exact_parts
            + 2.0 * prefix_parts
        )

    def exact_symbol(self, repo_id: RepoId, name: str) -> list[Symbol]:
        return self.symbols.by_qualified_name(repo_id, name) or self.symbols.by_name(repo_id, name)

    def text(
        self, repo_id: RepoId, root: Path, needle: str, limit: int = 40, max_files: int = 4000
    ) -> list[TextHit]:
        """Literal, case-insensitive scan of indexed files.

        Bounded by both hit count and file count so an unlucky query cannot walk
        a million-line tree. Reads from disk rather than a stored copy: the
        source is on the machine already and duplicating proprietary code into
        SQLite buys nothing.
        """
        needle_l = needle.lower()
        hits: list[TextHit] = []
        for sf in self.files.list(repo_id, limit=max_files):
            path = root / sf.rel_path
            try:
                with path.open("r", encoding="utf-8", errors="replace") as fh:
                    for lineno, line in enumerate(fh, start=1):
                        if needle_l in line.lower():
                            hits.append(TextHit(sf.rel_path, lineno, line.rstrip()[:300]))
                            if len(hits) >= limit:
                                return hits
            except OSError:
                continue
        return hits
