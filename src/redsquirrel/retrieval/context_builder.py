"""Assemble the bounded context that goes to the model.

This is the chokepoint the whole design rests on: nothing reaches the prompt
except what this class returns. That is what makes "do not load the repository
into the context" an enforced property rather than a guideline.

Priority order when the budget runs out. Pins are strong hints, but have their
own ceiling so attaching a large file cannot disable automatic codebase analysis:

    1. bounded pinned excerpts (user's explicit focus)
    2. exact symbol matches    (the thing they named)
    3. graph neighbours        (what it touches)
    4. lexical hits            (everything else, by score)

Whatever does not fit is counted in ``dropped_chunks`` and surfaced in the UI,
so a thin answer is explainable.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from collections.abc import Callable

from redsquirrel.config import RetrievalSettings
from redsquirrel.domain.ids import FileId, RepoId
from redsquirrel.domain.models import Symbol
from redsquirrel.domain.retrieval import ChunkSource, Citation, CodeChunk, ContextBundle, GraphFact
from redsquirrel.logging import get_logger
from redsquirrel.retrieval.slicer import CodeSlicer
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

log = get_logger(__name__)

_PRIORITY = {
    ChunkSource.PINNED: 0,
    ChunkSource.GRAPH: 1,
    ChunkSource.NEIGHBOUR: 2,
    ChunkSource.LEXICAL: 3,
}


@dataclass(slots=True)
class RetrievalInput:
    repo_id: RepoId
    root: Path
    pinned_paths: list[str]
    symbol_hits: list[tuple[Symbol, float]]
    graph_symbols: list[Symbol]
    facts: list[GraphFact]


def _contains(outer: CodeChunk, inner: CodeChunk) -> bool:
    """True when `inner`'s lines lie wholly inside `outer`'s, and they are not
    the same chunk. Equal ranges are handled by the identity test instead."""
    if outer is inner or outer.rel_path != inner.rel_path:
        return False
    if outer.start_line == inner.start_line and outer.end_line == inner.end_line:
        return False
    return outer.start_line <= inner.start_line and outer.end_line >= inner.end_line


def _absorb(keeper: CodeChunk, absorbed: CodeChunk) -> None:
    """Fold a discarded chunk's provenance into the one that replaces it.

    The keeper's text already covers the absorbed range, so only the metadata
    moves: the strongest source wins, the best score wins, and a symbol
    identity is preserved if the keeper had none.
    """
    if _PRIORITY[absorbed.source] < _PRIORITY[keeper.source]:
        keeper.source = absorbed.source
    keeper.score = max(keeper.score, absorbed.score)
    if keeper.symbol_id is None:
        keeper.symbol_id = absorbed.symbol_id
    if keeper.symbol_name is None:
        keeper.symbol_name = absorbed.symbol_name


class ContextBuilder:
    def __init__(
        self,
        files: FileDao,
        symbols: SymbolDao,
        settings: RetrievalSettings,
        tokenize: Callable[[str], list[int]],
    ) -> None:
        self.files = files
        self.symbols = symbols
        self.settings = settings
        self.tokenize = tokenize

    def build(self, request: RetrievalInput) -> ContextBundle:
        slicer = CodeSlicer(request.root, self.settings.chunk_context_lines)
        candidates: list[CodeChunk] = []
        boundary_cache: dict[FileId, list[Symbol]] = {}

        for rel_path in request.pinned_paths:
            sf = self.files.get_by_path(request.repo_id, rel_path)
            if sf is None:
                continue
            chunk = slicer.slice_whole_file(sf.id, sf.rel_path)
            if chunk:
                candidates.append(chunk)

        for symbol, score in request.symbol_hits:
            chunk = self._chunk_for_symbol(
                slicer, request.repo_id, symbol, ChunkSource.LEXICAL, score, boundary_cache
            )
            if chunk:
                candidates.append(chunk)

        for symbol in request.graph_symbols:
            chunk = self._chunk_for_symbol(
                slicer, request.repo_id, symbol, ChunkSource.GRAPH, 0.5, boundary_cache
            )
            if chunk:
                candidates.append(chunk)

        chunks = self._dedupe(candidates)
        for chunk in chunks:
            chunk.token_count = self._count(chunk.text)
        chunks.sort(key=lambda c: (_PRIORITY[c.source], -c.score))

        from redsquirrel.config import agent_runtime_limits, get_settings

        settings = getattr(self.files, "settings", None) or getattr(self.symbols, "settings", None)
        limits = agent_runtime_limits(settings or get_settings())
        facts = self._rank_facts(request.facts)[: min(self.settings.max_graph_facts, limits.max_graph_facts)]
        fact_tokens = sum(self._count(f.render()) for f in facts)

        budget = min(self.settings.context_token_budget, limits.context_token_budget)
        used = fact_tokens
        pinned_used = 0
        kept: list[CodeChunk] = []
        dropped = 0
        degraded: list[str] = []
        for chunk in chunks:
            if len(kept) >= min(self.settings.max_chunks, limits.max_chunks):
                dropped += 1
                continue
            cost = chunk.token_estimate
            if chunk.source is ChunkSource.PINNED:
                remaining = min(
                    min(self.settings.pinned_token_budget, limits.pinned_token_budget) - pinned_used,
                    budget - used,
                )
                if remaining <= 32:
                    dropped += 1
                    degraded.append("pinned context budget reached")
                    continue
                if cost > remaining:
                    self._truncate_to_tokens(chunk, remaining)
                    cost = chunk.token_estimate
                    degraded.append(f"pinned file {chunk.rel_path} was truncated")
                pinned_used += cost
            elif used + cost > budget:
                dropped += 1
                continue
            kept.append(chunk)
            used += cost

        return ContextBundle(
            chunks=kept,
            facts=facts,
            citations=self._citations(kept, facts),
            token_estimate=used,
            token_budget=budget,
            dropped_chunks=dropped,
            degraded_reasons=list(dict.fromkeys(degraded)),
        )

    # ---------------------------------------------------------------- helpers
    def _chunk_for_symbol(
        self,
        slicer: CodeSlicer,
        repo_id: RepoId,
        symbol: Symbol,
        source: ChunkSource,
        score: float,
        boundary_cache: dict[FileId, list[Symbol]],
    ) -> CodeChunk | None:
        sf = self.files.get(symbol.file_id)
        if sf is None:
            return None
        if symbol.file_id not in boundary_cache:
            boundary_cache[symbol.file_id] = self.symbols.for_file(symbol.file_id)
        chunk = slicer.slice_range(
            symbol.file_id, sf.rel_path, symbol.start_line, symbol.end_line,
            source=source, score=score, symbol_name=symbol.qualified_name,
            file_symbols=boundary_cache[symbol.file_id],
        )
        if chunk is not None:
            chunk.symbol_id = symbol.id
        return chunk

    def _truncate_to_tokens(self, chunk: CodeChunk, token_limit: int) -> None:
        if chunk.token_count <= token_limit:
            return
        low, high = 0, len(chunk.text)
        while low < high:
            middle = (low + high + 1) // 2
            if self._count(chunk.text[:middle]) <= token_limit:
                low = middle
            else:
                high = middle - 1
        text = chunk.text[:low]
        if "\n" in text:
            text = text.rsplit("\n", 1)[0]
        kept_lines = max(1, text.count("\n") + 1)
        chunk.text = text + "\n// [pinned excerpt truncated by context budget]"
        chunk.end_line = min(chunk.end_line, chunk.start_line + kept_lines - 1)
        while chunk.text and self._count(chunk.text) > token_limit:
            chunk.text = chunk.text[:-1]
        chunk.token_count = self._count(chunk.text)

    def _count(self, text: str) -> int:
        return len(self.tokenize(text))

    @staticmethod
    def _dedupe(chunks: list[CodeChunk]) -> list[CodeChunk]:
        """Collapse repeated symbols, not merely overlapping source ranges.

        Adjacent symbol chunks can legitimately share blank context lines. An
        overlap test used to discard the second symbol in that case. Symbol ids
        identify real duplicates; exact anonymous ranges cover the remaining
        callers. A pinned range still subsumes excerpts wholly inside it.
        """
        kept: list[CodeChunk] = []
        for chunk in chunks:
            container = next(
                (existing for existing in kept if _contains(existing, chunk)), None
            )
            if container is not None:
                _absorb(container, chunk)
                continue

            for existing in [e for e in kept if _contains(chunk, e)]:
                _absorb(chunk, existing)
                kept.remove(existing)

            duplicate = next(
                (existing for existing in kept if ContextBuilder._same_chunk(existing, chunk)),
                None,
            )
            if duplicate is None:
                kept.append(chunk)
                continue

            if _PRIORITY[chunk.source] < _PRIORITY[duplicate.source]:
                duplicate.source = chunk.source
            duplicate.score = max(duplicate.score, chunk.score)
            if chunk.end_line - chunk.start_line > duplicate.end_line - duplicate.start_line:
                duplicate.start_line = chunk.start_line
                duplicate.end_line = chunk.end_line
                duplicate.text = chunk.text
            if duplicate.symbol_id is None:
                duplicate.symbol_id = chunk.symbol_id
            if duplicate.symbol_name is None:
                duplicate.symbol_name = chunk.symbol_name
        return kept

    @staticmethod
    def _same_chunk(left: CodeChunk, right: CodeChunk) -> bool:
        if left.rel_path != right.rel_path:
            return False
        if left.symbol_id is not None and right.symbol_id is not None:
            return left.symbol_id == right.symbol_id
        return (
            left.start_line == right.start_line
            and left.end_line == right.end_line
            and left.symbol_name == right.symbol_name
        )

    @staticmethod
    def _rank_facts(facts: list[GraphFact]) -> list[GraphFact]:
        return sorted(facts, key=lambda f: -f.confidence)

    @staticmethod
    def _citations(chunks: list[CodeChunk], facts: list[GraphFact]) -> list[Citation]:
        cites = [
            Citation(rel_path=c.rel_path, start_line=c.start_line, end_line=c.end_line,
                     symbol_name=c.symbol_name, source=c.source)
            for c in chunks
        ]
        seen = {c.rel_path for c in cites}
        for fact in facts:
            if fact.rel_path and fact.rel_path not in seen:
                seen.add(fact.rel_path)
                cites.append(Citation(rel_path=fact.rel_path, source=ChunkSource.GRAPH))
        return cites


def render_context(bundle: ContextBundle) -> str:
    """Flatten a bundle into the prompt block.

    Plain delimited text, not JSON: an 8B model follows this far more reliably,
    and the line numbers let it cite precisely.
    """
    parts: list[str] = []
    if bundle.facts:
        parts.append("## Known relationships (from the code graph)")
        parts.extend(f"- {f.render()}" for f in bundle.facts)
        parts.append("")
    if bundle.chunks:
        parts.append("## Source excerpts")
        for chunk in bundle.chunks:
            header = f"### {chunk.rel_path}:{chunk.start_line}-{chunk.end_line}"
            if chunk.symbol_name:
                header += f"  ({chunk.symbol_name})"
            parts.append(header)
            parts.append("```cpp")
            parts.append(chunk.text)
            parts.append("```")
            parts.append("")
    if bundle.dropped_chunks:
        parts.append(
            f"_Note: {bundle.dropped_chunks} further excerpt(s) matched but did not fit "
            f"the context budget. Say so if the answer needs them._"
        )
    if bundle.degraded_reasons:
        parts.append("_Retrieval notes: " + "; ".join(bundle.degraded_reasons) + "._")
    return "\n".join(parts)
