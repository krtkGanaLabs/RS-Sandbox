"""Syntax colour spans for display, from the same tree-sitter grammar the index uses.

Returns, per line, ``(start_col, end_col, kind)`` in characters (not bytes), with
kinds matching the UI's syntax tokens: keyword, type, string, comment, number,
function. Computed once per file when a diff or code view is built - never per
frame. Without tree-sitter installed it returns no spans and the text is simply
shown uncoloured.
"""

from __future__ import annotations

import threading
from typing import Any

Span = tuple[int, int, str]

_STRINGS = {"string_literal", "raw_string_literal", "char_literal", "system_lib_string",
            "concatenated_string"}
_TYPES = {"primitive_type", "type_identifier", "sized_type_specifier", "auto",
          "namespace_identifier"}
_FUNCTION_PARENTS = {"function_declarator", "call_expression"}

_local = threading.local()   # tree-sitter parsers are not thread-safe: one per thread


def _parser() -> Any | None:
    if not hasattr(_local, "parser"):
        try:
            import tree_sitter_cpp
            from tree_sitter import Language, Parser
            language = Language(tree_sitter_cpp.language())
            try:
                _local.parser = Parser(language)
            except TypeError:  # pragma: no cover - older binding
                _local.parser = Parser()
                _local.parser.set_language(language)
        except Exception:  # noqa: BLE001 - highlighting is optional
            _local.parser = None
    return _local.parser


def _kind(node: Any) -> str | None:
    kind = node.type
    if kind == "comment":
        return "comment"
    if kind in _STRINGS:
        return "string"
    if kind == "number_literal":
        return "number"
    if kind in _TYPES:
        return "type"
    if kind in ("identifier", "field_identifier", "qualified_identifier") and node.parent is not None \
            and node.parent.type in _FUNCTION_PARENTS:
        return "function"
    if not node.is_named and kind.isalpha():
        return "keyword"            # anonymous nodes like `if`, `return`, `const`
    return None


def highlight(text: str) -> list[list[Span]]:
    lines = text.splitlines()
    spans: list[list[Span]] = [[] for _ in lines]
    parser = _parser()
    if parser is None or not lines:
        return spans
    data = text.encode("utf-8")
    raw_lines = data.splitlines()

    def column(row: int, byte_col: int) -> int:
        line = raw_lines[row] if row < len(raw_lines) else b""
        return len(line[:byte_col].decode("utf-8", "ignore"))

    def emit(node: Any, kind: str) -> None:
        (row0, col0), (row1, col1) = node.start_point, node.end_point
        for row in range(row0, min(row1, len(lines) - 1) + 1):
            start = column(row, col0) if row == row0 else 0
            end = column(row, col1) if row == row1 else len(lines[row])
            if end > start:
                spans[row].append((start, end, kind))

    stack = [parser.parse(data).root_node]
    while stack:
        node = stack.pop()
        kind = _kind(node)
        if kind is not None:
            emit(node, kind)
            if kind in ("string", "comment"):
                continue            # do not colour inside strings and comments
        stack.extend(node.children)
    for row in spans:
        row.sort()
    return spans
