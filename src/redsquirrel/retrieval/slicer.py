"""Turn file ranges into CodeChunks.

Chunks are symbol-shaped, not fixed-size: a function with a few lines of
surrounding context is what a reader needs, and it is also what fits a small
context window without wasting it on half a class.
"""

from __future__ import annotations

from collections.abc import Sequence
from pathlib import Path

from redsquirrel.domain.ids import FileId
from redsquirrel.domain.models import Symbol
from redsquirrel.domain.retrieval import ChunkSource, CodeChunk
from redsquirrel.errors import PathEscapesRepository
from redsquirrel.ingest.scanner import decode_source
from redsquirrel.logging import get_logger

log = get_logger(__name__)

MAX_CHUNK_LINES = 200


def safe_join(root: Path, rel_path: str) -> Path:
    """Resolve ``rel_path`` inside ``root`` or refuse.

    The agent chooses path arguments, so containment is re-verified on every
    read rather than trusted from whoever called. ``..`` and absolute paths and
    Windows drive-relative paths all fail here.
    """
    root_resolved = root.resolve()
    candidate = (root_resolved / rel_path).resolve()
    if not candidate.is_relative_to(root_resolved):
        raise PathEscapesRepository(f"{rel_path!r} resolves outside the repository root")
    return candidate


class CodeSlicer:
    def __init__(self, root: Path, context_lines: int = 4) -> None:
        self.root = root
        self.context_lines = context_lines
        self._cache: dict[str, list[str]] = {}

    def lines(self, rel_path: str) -> list[str]:
        if rel_path not in self._cache:
            path = safe_join(self.root, rel_path)
            self._cache[rel_path] = decode_source(path.read_bytes()).splitlines()
        return self._cache[rel_path]

    def slice_range(
        self,
        file_id: FileId,
        rel_path: str,
        start_line: int,
        end_line: int,
        source: ChunkSource = ChunkSource.LEXICAL,
        score: float = 0.0,
        symbol_name: str | None = None,
        file_symbols: Sequence[Symbol] = (),
    ) -> CodeChunk | None:
        """Read a bounded source range with optional symbol-aware padding.

        ``start_line`` and ``end_line`` describe the target symbol. Context may
        extend into whitespace around it, but never into a distinct symbol
        that is wholly before or after the target. Containing symbols (for
        example a class around an inline method) deliberately do not clip it.
        """
        try:
            all_lines = self.lines(rel_path)
        except (OSError, PathEscapesRepository) as exc:
            log.warning("cannot slice %s: %s", rel_path, exc)
            return None
        start = max(1, start_line - self.context_lines)
        end = min(len(all_lines), end_line + self.context_lines)
        start, end = self._snap_to_symbol_boundaries(
            start, end, start_line, end_line, file_symbols
        )
        truncated = end - start + 1 > MAX_CHUNK_LINES
        if truncated:
            # Very large function: show the head and mark the truncation rather
            # than silently consuming the whole context budget.
            end = start + MAX_CHUNK_LINES - 1
            body = all_lines[start - 1 : end]
        else:
            body = all_lines[start - 1 : end]
        numbered = "\n".join(f"{start + i:>6} | {ln}" for i, ln in enumerate(body))
        if truncated:
            numbered += f"\n// ... truncated at {MAX_CHUNK_LINES} lines ..."
        return CodeChunk(
            file_id=file_id, rel_path=rel_path, start_line=start, end_line=end,
            text=numbered, source=source, score=score, symbol_name=symbol_name,
        )

    @staticmethod
    def _snap_to_symbol_boundaries(
        padded_start: int,
        padded_end: int,
        target_start: int,
        target_end: int,
        file_symbols: Sequence[Symbol],
    ) -> tuple[int, int]:
        """Keep padding out of adjacent symbols without clipping the target."""
        previous_end = max(
            (
                symbol.end_line
                for symbol in file_symbols
                if padded_start <= symbol.end_line < target_start
            ),
            default=None,
        )
        next_start = min(
            (
                symbol.start_line
                for symbol in file_symbols
                if target_end < symbol.start_line <= padded_end
            ),
            default=None,
        )
        if previous_end is not None:
            padded_start = previous_end + 1
        if next_start is not None:
            padded_end = next_start - 1
        return padded_start, padded_end

    def slice_symbol(self, symbol: Symbol, source: ChunkSource, score: float = 0.0) -> CodeChunk | None:
        chunk = self.slice_range(
            symbol.file_id, self._path_for(symbol), symbol.start_line, symbol.end_line,
            source=source, score=score, symbol_name=symbol.qualified_name,
        )
        if chunk is not None:
            chunk.symbol_id = symbol.id
        return chunk

    def slice_whole_file(self, file_id: FileId, rel_path: str, max_lines: int = 400) -> CodeChunk | None:
        try:
            total = len(self.lines(rel_path))
        except (OSError, PathEscapesRepository):
            return None
        return self.slice_range(
            file_id, rel_path, 1, min(total, max_lines), source=ChunkSource.PINNED, score=1.0
        )

    def _path_for(self, symbol: Symbol) -> str:
        raise NotImplementedError(
            "Symbol carries file_id, not rel_path. The context builder resolves the path "
            "via FileDao and calls slice_range directly; this shortcut exists only to make "
            "the omission explicit rather than silently wrong."
        )
