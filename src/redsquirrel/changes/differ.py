"""Unified diff generation.

Uses stdlib ``difflib``. A C++-aware structural diff would be nicer but is not a
V1 requirement, and difflib's output is exactly what every diff viewer already
understands - including the one in Visual Studio, if the extension later hands
the file off to VS's own comparison window.
"""

from __future__ import annotations

import difflib

from redsquirrel.domain.proposals import DiffHunk, FileDiff, ProposedFile


def _split(text: str) -> list[str]:
    return text.splitlines()


def make_diff(rel_path: str, original: str, proposed: str, context: int = 3) -> FileDiff:
    old, new = _split(original), _split(proposed)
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
        hunks=_hunks(old, new, context),
        lines_added=added,
        lines_removed=removed,
        unified=unified,
    )


def _hunks(old: list[str], new: list[str], context: int) -> list[DiffHunk]:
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
        for tag, i1, i2, j1, j2 in group:
            if tag == "equal":
                hunk.lines.extend(f" {ln}" for ln in old[i1:i2])
            else:
                hunk.lines.extend(f"-{ln}" for ln in old[i1:i2])
                hunk.lines.extend(f"+{ln}" for ln in new[j1:j2])
        hunks.append(hunk)
    return hunks


def diff_proposal(files: list[ProposedFile]) -> list[FileDiff]:
    return [make_diff(f.rel_path, f.original_text, f.proposed_text) for f in files]


def is_noop(diff: FileDiff) -> bool:
    """A proposal that changes nothing should be reported as such rather than
    shown as an empty diff the user has to squint at."""
    return diff.lines_added == 0 and diff.lines_removed == 0
