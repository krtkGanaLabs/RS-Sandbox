"""Unified diff generation.

Uses stdlib ``difflib``. A C++-aware structural diff would be nicer but is not a
V1 requirement, and difflib's output is exactly what every diff viewer already
understands - including the one in Visual Studio, if the extension later hands
the file off to VS's own comparison window.
"""

from __future__ import annotations

import difflib
import re

from redsquirrel.domain.proposals import DiffHunk, FileDiff, ProposedFile


def _split(text: str) -> list[str]:
    return text.splitlines()


def make_diff(rel_path: str, original: str, proposed: str, context: int = 3,
              highlight: bool = True) -> FileDiff:
    old, new = _split(original), _split(proposed)
    old_syntax = new_syntax = None
    if highlight and _is_cpp(rel_path):
        from redsquirrel.ingest.highlight import highlight as syntax_spans
        old_syntax, new_syntax = syntax_spans(original), syntax_spans(proposed)
    unified = "\n".join(
        difflib.unified_diff(
            old, new,
            fromfile=f"a/{rel_path}", tofile=f"b/{rel_path}",
            lineterm="", n=context,
        )
    )
    added = sum(1 for ln in unified.splitlines() if ln.startswith("+") and not ln.startswith("+++"))
    removed = sum(1 for ln in unified.splitlines() if ln.startswith("-") and not ln.startswith("---"))
    return FileDiff(
        rel_path=rel_path,
        hunks=_hunks(old, new, context, old_syntax, new_syntax),
        lines_added=added,
        lines_removed=removed,
        unified=unified,
    )


def _is_cpp(rel_path: str) -> bool:
    return rel_path.lower().endswith((".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx",
                                      ".inl", ".ixx", ".cppm"))


_TOKEN = re.compile(r"\w+|\s+|[^\w\s]")
_SIMILAR_ENOUGH = 0.3   # below this a line was rewritten, not edited: no word marks


def word_spans(old_line: str, new_line: str) -> tuple[list[tuple[int, int, str]], list[tuple[int, int, str]]]:
    """Character spans of the words that differ between two versions of a line."""
    a, b = _TOKEN.findall(old_line), _TOKEN.findall(new_line)
    matcher = difflib.SequenceMatcher(a=a, b=b, autojunk=False)
    if matcher.ratio() < _SIMILAR_ENOUGH:
        return [], []
    a_at = [0]
    for token in a:
        a_at.append(a_at[-1] + len(token))
    b_at = [0]
    for token in b:
        b_at.append(b_at[-1] + len(token))
    removed, added = [], []
    for tag, i1, i2, j1, j2 in matcher.get_opcodes():
        if tag == "equal":
            continue
        if i2 > i1 and old_line[a_at[i1]:a_at[i2]].strip():
            removed.append((a_at[i1], a_at[i2], "remove_strong"))
        if j2 > j1 and new_line[b_at[j1]:b_at[j2]].strip():
            added.append((b_at[j1], b_at[j2], "add_strong"))
    return removed, added


def _hunks(old: list[str], new: list[str], context: int,
           old_syntax: list | None = None, new_syntax: list | None = None) -> list[DiffHunk]:
    """Structured hunks for a side-by-side viewer.

    The ImGui panel renders from these rather than parsing the unified text: it
    needs per-line old/new indices to line up two columns, which the textual
    form makes you re-derive.
    """
    matcher = difflib.SequenceMatcher(a=old, b=new, autojunk=False)
    hunks: list[DiffHunk] = []
    for group in matcher.get_grouped_opcodes(context):
        first, last = group[0], group[-1]
        hunk = DiffHunk(
            old_start=first[1] + 1, old_count=last[2] - first[1],
            new_start=first[3] + 1, new_count=last[4] - first[3],
        )
        def syntax(table: list | None, index: int) -> list[tuple[int, int, str]]:
            return list(table[index]) if table is not None and index < len(table) else []

        for tag, i1, i2, j1, j2 in group:
            if tag == "equal":
                for i in range(i1, i2):
                    hunk.lines.append(f" {old[i]}")
                    hunk.spans.append(syntax(old_syntax, i))
                continue
            removed_marks: dict[int, list] = {}
            added_marks: dict[int, list] = {}
            if tag == "replace":   # pair lines in order to find the changed words
                for offset in range(min(i2 - i1, j2 - j1)):
                    gone, came = word_spans(old[i1 + offset], new[j1 + offset])
                    removed_marks[i1 + offset], added_marks[j1 + offset] = gone, came
            for i in range(i1, i2):
                hunk.lines.append(f"-{old[i]}")
                hunk.spans.append(removed_marks.get(i, []) + syntax(old_syntax, i))
            for j in range(j1, j2):
                hunk.lines.append(f"+{new[j]}")
                hunk.spans.append(added_marks.get(j, []) + syntax(new_syntax, j))
        hunks.append(hunk)
    return hunks


def diff_proposal(files: list[ProposedFile]) -> list[FileDiff]:
    return [make_diff(f.rel_path, f.original_text, f.proposed_text) for f in files]


def is_noop(diff: FileDiff) -> bool:
    """A proposal that changes nothing should be reported as such rather than
    shown as an empty diff the user has to squint at."""
    return diff.lines_added == 0 and diff.lines_removed == 0
