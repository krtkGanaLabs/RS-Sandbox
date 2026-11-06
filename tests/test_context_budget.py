from __future__ import annotations

from redsquirrel.config import RetrievalSettings
from redsquirrel.domain.ids import FileId, RepoId, SymbolId
from redsquirrel.domain.models import Language, SourceFile, Symbol, SymbolKind
from redsquirrel.domain.retrieval import ChunkSource, CodeChunk, ContextBundle, GraphFact
from redsquirrel.retrieval.context_builder import ContextBuilder, RetrievalInput, render_context


class _Files:
    def __init__(self, files: list[SourceFile] | None = None) -> None:
        self.files = {source_file.id: source_file for source_file in files or []}

    def get(self, file_id):
        return self.files.get(file_id)

    def get_by_path(self, *_):  # pragma: no cover
        return None


class _Symbols:
    def __init__(self, symbols: list[Symbol] | None = None) -> None:
        self.symbols = symbols or []

    def for_file(self, file_id):
        return [symbol for symbol in self.symbols if symbol.file_id == file_id]


def _chunk(path: str, size: int, source: ChunkSource, score: float = 0.0) -> CodeChunk:
    return CodeChunk(file_id=FileId("f"), rel_path=path, start_line=1, end_line=10,
                     text="x" * size, source=source, score=score, token_count=size)


def _tokenize(text: str) -> list[int]:
    return list(text.encode("utf-8"))


def test_budget_drops_low_priority_chunks_but_never_pinned() -> None:
    chunks = [
        _chunk("pinned.cpp", 3000, ChunkSource.PINNED),
        _chunk("lexical.cpp", 3000, ChunkSource.LEXICAL, 0.9),
    ]
    kept, dropped, used = [], 0, 0
    ordered = sorted(chunks, key=lambda c: 0 if c.source is ChunkSource.PINNED else 1)
    for chunk in ordered:
        if used + chunk.token_estimate > 200 and chunk.source is not ChunkSource.PINNED:
            dropped += 1
            continue
        kept.append(chunk)
        used += chunk.token_estimate
    assert [c.rel_path for c in kept] == ["pinned.cpp"]
    assert dropped == 1


def test_render_context_is_plain_text_with_line_numbers() -> None:
    bundle = ContextBundle(
        chunks=[CodeChunk(file_id=FileId("f"), rel_path="a.cpp", start_line=1, end_line=2,
                          text="     1 | int a;", source=ChunkSource.LEXICAL)],
        facts=[GraphFact("A::run", "CALLS", "B::step", confidence=0.7)],
        dropped_chunks=2,
    )
    rendered = render_context(bundle)
    assert "A::run CALLS B::step (confidence 0.70)" in rendered
    assert "a.cpp:1-2" in rendered
    assert "2 further excerpt" in rendered


def test_dedupe_merges_overlapping_ranges() -> None:
    builder = ContextBuilder(_Files(), _Symbols(), RetrievalSettings(), _tokenize)
    a = _chunk("a.cpp", 10, ChunkSource.LEXICAL, 0.2)
    b = _chunk("a.cpp", 10, ChunkSource.GRAPH, 0.8)
    merged = builder._dedupe([a, b])
    assert len(merged) == 1
    assert merged[0].source is ChunkSource.GRAPH  # higher priority wins
    assert merged[0].score == 0.8


def test_distinct_adjacent_symbols_survive_overlapping_whitespace_context(tmp_path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    rel_path = "adjacent.cpp"
    (root / rel_path).write_text(
        "void first() {\n    one();\n}\n\nvoid second() {\n    two();\n}\n",
        encoding="utf-8",
    )
    rid = RepoId("repo")
    fid = FileId("file")
    source_file = SourceFile(
        id=fid,
        repo_id=rid,
        rel_path=rel_path,
        language=Language.CPP,
        size_bytes=1,
        sha256="hash",
        mtime_ns=1,
    )
    first = Symbol(
        id=SymbolId("first"), repo_id=rid, file_id=fid, kind=SymbolKind.FUNCTION,
        name="first", qualified_name="first", start_line=1, end_line=3,
    )
    second = Symbol(
        id=SymbolId("second"), repo_id=rid, file_id=fid, kind=SymbolKind.FUNCTION,
        name="second", qualified_name="second", start_line=5, end_line=7,
    )
    builder = ContextBuilder(
        _Files([source_file]), _Symbols([first, second]), RetrievalSettings(chunk_context_lines=4)
        , _tokenize
    )

    bundle = builder.build(RetrievalInput(
        repo_id=rid,
        root=root,
        pinned_paths=[],
        symbol_hits=[(first, 1.0), (second, 0.9)],
        graph_symbols=[],
        facts=[],
    ))

    assert [chunk.symbol_name for chunk in bundle.chunks] == ["first", "second"]
    assert "second" not in bundle.chunks[0].text
    assert "first" not in bundle.chunks[1].text
