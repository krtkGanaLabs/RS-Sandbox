"""Diff colouring: changed words are marked, syntax spans line up with the text."""

from __future__ import annotations

import pytest

from redsquirrel.changes.differ import make_diff, word_spans


def test_word_spans_mark_only_the_changed_words() -> None:
    removed, added = word_spans("int retries = 3;", "int retries = 5;")
    assert removed == [(14, 15, "remove_strong")] and added == [(14, 15, "add_strong")]


def test_rewritten_lines_get_no_word_marks() -> None:
    assert word_spans("return a + b;", "for (auto& item : list) {}") == ([], [])


def test_hunk_spans_align_with_lines_without_tree_sitter() -> None:
    diff = make_diff("notes.txt", "a\nretry = 3\nb\n", "a\nretry = 5\nb\n")
    hunk = diff.hunks[0]
    assert len(hunk.spans) == len(hunk.lines)
    changed = dict(zip(hunk.lines, hunk.spans))
    assert changed["-retry = 3"] == [(8, 9, "remove_strong")]
    assert changed["+retry = 5"] == [(8, 9, "add_strong")]


def test_cpp_lines_get_syntax_spans() -> None:
    pytest.importorskip("tree_sitter_cpp")
    from redsquirrel.ingest.highlight import highlight

    spans = highlight('int main() {\n  return 0; // done\n}\n')
    kinds = {kind for line in spans for (_s, _e, kind) in line}
    assert {"type", "function", "keyword", "number", "comment"} <= kinds
    assert (0, 3, "type") in spans[0]
