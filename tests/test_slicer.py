from __future__ import annotations

from pathlib import Path

from redsquirrel.domain.ids import FileId, RepoId, SymbolId
from redsquirrel.domain.models import Symbol, SymbolKind
from redsquirrel.domain.retrieval import ChunkSource
from redsquirrel.retrieval.slicer import MAX_CHUNK_LINES, CodeSlicer


def _symbol(
    file_id: FileId,
    name: str,
    start_line: int,
    end_line: int,
    kind: SymbolKind = SymbolKind.FUNCTION,
) -> Symbol:
    return Symbol(
        id=SymbolId(name),
        repo_id=RepoId("repo"),
        file_id=file_id,
        kind=kind,
        name=name,
        qualified_name=name,
        start_line=start_line,
        end_line=end_line,
    )


def _write_source(root: Path, lines: list[str]) -> str:
    rel_path = "adjacent.cpp"
    (root / rel_path).write_text("\n".join(lines) + "\n", encoding="utf-8")
    return rel_path


def test_padding_stops_before_the_next_symbol(tmp_path: Path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    rel_path = _write_source(root, [
        "// file header",
        "void first() {",
        "    work();",
        "}",
        "",
        "void second() {",
        "    should_not_leak();",
        "}",
    ])
    fid = FileId("file")
    first = _symbol(fid, "first", 2, 4)
    second = _symbol(fid, "second", 6, 8)

    chunk = CodeSlicer(root, context_lines=4).slice_range(
        fid,
        rel_path,
        first.start_line,
        first.end_line,
        symbol_name=first.qualified_name,
        file_symbols=[first, second],
    )

    assert chunk is not None
    assert (chunk.start_line, chunk.end_line) == (1, 5)
    assert "work();" in chunk.text
    assert "second" not in chunk.text
    assert "should_not_leak" not in chunk.text


def test_padding_starts_after_the_previous_symbol(tmp_path: Path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    rel_path = _write_source(root, [
        "// file header",
        "void first() {",
        "    should_not_leak();",
        "}",
        "",
        "void second() {",
        "    work();",
        "}",
        "// file footer",
    ])
    fid = FileId("file")
    first = _symbol(fid, "first", 2, 4)
    second = _symbol(fid, "second", 6, 8)

    chunk = CodeSlicer(root, context_lines=4).slice_range(
        fid,
        rel_path,
        second.start_line,
        second.end_line,
        symbol_name=second.qualified_name,
        file_symbols=[first, second],
    )

    assert chunk is not None
    assert (chunk.start_line, chunk.end_line) == (5, 9)
    assert "work();" in chunk.text
    assert "first" not in chunk.text
    assert "should_not_leak" not in chunk.text


def test_containing_class_does_not_clip_a_method(tmp_path: Path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    rel_path = _write_source(root, [
        "class Worker {",
        "public:",
        "    void first() {",
        "        work();",
        "    }",
        "",
        "    void second() {",
        "        should_not_leak();",
        "    }",
        "};",
    ])
    fid = FileId("file")
    owner = _symbol(fid, "Worker", 1, 10, SymbolKind.CLASS)
    first = _symbol(fid, "Worker::first", 3, 5, SymbolKind.METHOD)
    second = _symbol(fid, "Worker::second", 7, 9, SymbolKind.METHOD)

    chunk = CodeSlicer(root, context_lines=4).slice_range(
        fid,
        rel_path,
        first.start_line,
        first.end_line,
        symbol_name=first.qualified_name,
        file_symbols=[owner, first, second],
    )

    assert chunk is not None
    assert (chunk.start_line, chunk.end_line) == (1, 6)
    assert "class Worker" in chunk.text
    assert "second" not in chunk.text
    assert "should_not_leak" not in chunk.text


def test_chunk_limit_counts_source_lines_exactly(tmp_path: Path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    rel_path = _write_source(root, [f"line {line}" for line in range(1, MAX_CHUNK_LINES + 2)])

    chunk = CodeSlicer(root, context_lines=0).slice_range(
        FileId("file"),
        rel_path,
        1,
        MAX_CHUNK_LINES + 1,
        source=ChunkSource.LEXICAL,
    )

    assert chunk is not None
    assert chunk.end_line == MAX_CHUNK_LINES
    assert f"line {MAX_CHUNK_LINES}" in chunk.text
    assert f"line {MAX_CHUNK_LINES + 1}" not in chunk.text
    assert chunk.text.splitlines()[-1] == f"// ... truncated at {MAX_CHUNK_LINES} lines ..."
