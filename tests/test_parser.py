from __future__ import annotations

import json

import pytest

from cairn.domain.models import Language, SymbolKind

pytest.importorskip("tree_sitter_cpp")

from cairn.ingest.parsers.treesitter_cpp import TreeSitterCppParser  # noqa: E402


@pytest.fixture(scope="module")
def parser() -> TreeSitterCppParser:
    return TreeSitterCppParser()


def _parse(parser, path, root):
    return parser.parse(path, (root / path).read_bytes(), Language.CPP)


def test_extracts_classes_and_inheritance(parser, sample_repo) -> None:
    parsed = _parse(parser, "core/session.h", sample_repo)
    classes = {s.qualified_name for s in parsed.symbols
               if s.kind in (SymbolKind.CLASS, SymbolKind.STRUCT)}
    assert "net::Transport" in classes
    assert "net::SessionManager" in classes
    assert any(i.derived_qualified_name == "net::SessionManager" and i.base_name == "Transport"
               for i in parsed.inherits)


def test_extracts_methods_and_calls(parser, sample_repo) -> None:
    parsed = _parse(parser, "core/session.cpp", sample_repo)
    names = {s.qualified_name for s in parsed.symbols}
    assert "net::SessionManager::reconnect" in names
    callees = {c.callee_name for c in parsed.call_sites}
    assert "send" in callees
    inside = {c.callee_name: c.enclosing_qualified_name for c in parsed.call_sites}
    assert inside["send"].endswith("reconnect") or inside["send"].endswith("send")


def test_extracts_includes(parser, sample_repo) -> None:
    parsed = _parse(parser, "core/session.cpp", sample_repo)
    assert any(i.target == "core/session.h" and not i.is_system for i in parsed.includes)


def test_extracts_function_with_reference_return_type(parser) -> None:
    parsed = parser.parse(
        "logger.cpp",
        b"Logger& Logger::instance() { static Logger value; return value; }\n",
        Language.CPP,
    )

    assert any(
        symbol.qualified_name == "Logger::instance"
        and symbol.span.start_line == 1
        and symbol.span.end_line == 1
        for symbol in parsed.symbols
    )


def test_malformed_file_does_not_raise(parser) -> None:
    broken = b"class Foo { void bar( ; };  #include <"
    parsed = parser.parse("broken.cpp", broken, Language.CPP)
    assert parsed.has_errors
    assert isinstance(parsed.symbols, list)  # degraded, not crashed


def test_indexes_cpp20_modules_concepts_and_macros(parser) -> None:
    parsed = parser.parse(
        "feature.ixx",
        b"""export module orbit.feature;
#define ORBIT_ENABLED 1
template <typename T>
concept Runnable = requires(T value) { value.run(); };
""",
        Language.CPP,
    )
    found = {(symbol.kind, symbol.name) for symbol in parsed.symbols}
    assert (SymbolKind.MODULE, "orbit.feature") in found
    assert (SymbolKind.MACRO, "ORBIT_ENABLED") in found
    assert (SymbolKind.CONCEPT, "Runnable") in found


def test_hybrid_uses_compile_database_and_resolves_calls(tmp_path) -> None:
    pytest.importorskip("clang.cindex")
    from cairn.ingest.parsers.libclang_cpp import HybridCppParser

    source = tmp_path / "worker.cpp"
    source.write_text(
        "void target() {}\nvoid caller() { target(); }\n", encoding="utf-8"
    )
    (tmp_path / "compile_commands.json").write_text(json.dumps([{
        "directory": str(tmp_path),
        "file": str(source),
        "arguments": ["clang-cl", "/std:c++20", "/c", str(source)],
    }]), encoding="utf-8")

    parsed = HybridCppParser(root=tmp_path).parse(
        "worker.cpp", source.read_bytes(), Language.CPP
    )

    assert parsed.backend == "hybrid:libclang"
    call = next(call for call in parsed.call_sites if call.callee_name == "target")
    assert call.resolved_qualified_name == "target"
