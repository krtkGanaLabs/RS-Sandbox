"""Split documents into headed sections.

A document is not a translation unit, so it gets no parser backend and no
grammar. What it has instead is structure that people already navigate by: a
heading and the lines beneath it. Treating that as the unit gives every
downstream mechanism something it already knows how to handle - a name to
search, a line range to slice, a citation to print - without adding a second
retrieval path beside the one that serves code.

Deliberately regex-shaped and dependency-free. Markdown parsers disagree about
almost everything except that a line starting with ``#`` is a heading, and the
disagreements are about rendering, which is not what this is for.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

from redsquirrel.domain.models import Language

_ATX = re.compile(r"^(#{1,6})\s+(.+?)\s*#*\s*$")
_SETEXT = re.compile(r"^(=+|-+)\s*$")
_RST_UNDERLINE = re.compile(r"^([=\-~^\"'`*+#])\1{2,}\s*$")
_FENCE = re.compile(r"^\s*(```|~~~)")

# Build files have no headings. Their structure is the commands themselves, and
# the useful unit is the whole file: they are small, and a CMakeLists.txt read
# half-way is worse than useless for answering how something is built.
_MAX_BODY_CHARS = 4000


@dataclass(slots=True)
class DocSection:
    heading: str
    level: int
    start_line: int
    end_line: int
    body: str
    ancestors: list[str] = field(default_factory=list)

    @property
    def qualified_name(self) -> str:
        """``Building > Windows`` - readable in a citation, and unique enough
        within a file that two ``Notes`` sections do not collide."""
        return " > ".join([*self.ancestors, self.heading])


def split_document(text: str, rel_path: str, language: Language) -> list[DocSection]:
    lines = text.splitlines()
    if not lines:
        return []
    if language is Language.BUILD:
        return [_whole_file(lines, rel_path)]

    starts = _heading_lines(lines)
    if not starts:
        return [_whole_file(lines, rel_path)]

    sections: list[DocSection] = []
    stack: list[tuple[int, str]] = []
    for position, (line_no, level, title, body_start) in enumerate(starts):
        end = starts[position + 1][0] - 1 if position + 1 < len(starts) else len(lines)
        while stack and stack[-1][0] >= level:
            stack.pop()
        body = "\n".join(lines[body_start:end]).strip()
        sections.append(DocSection(
            heading=title, level=level, start_line=line_no, end_line=max(line_no, end),
            body=body[:_MAX_BODY_CHARS], ancestors=[t for _, t in stack],
        ))
        stack.append((level, title))

    # Anything above the first heading is still content - a one-paragraph README
    # with a title further down would otherwise be indexed from the title only.
    if starts[0][0] > 1:
        preamble = "\n".join(lines[: starts[0][0] - 1]).strip()
        if preamble:
            sections.insert(0, DocSection(
                heading=rel_path.rsplit("/", 1)[-1], level=1, start_line=1,
                end_line=starts[0][0] - 1, body=preamble[:_MAX_BODY_CHARS],
            ))
    return sections


def _whole_file(lines: list[str], rel_path: str) -> DocSection:
    return DocSection(
        heading=rel_path.rsplit("/", 1)[-1], level=1, start_line=1,
        end_line=len(lines), body="\n".join(lines).strip()[:_MAX_BODY_CHARS],
    )


def _heading_lines(lines: list[str]) -> list[tuple[int, int, str, int]]:
    """(1-based heading line, level, title, 0-based first body line).

    The body start is carried separately because the two heading syntaxes put
    the title in different places: an ATX heading occupies one line, a setext
    heading occupies two, and slicing from the wrong one puts a row of dashes
    at the top of the section.

    Fenced code is skipped.

    Fenced blocks matter: a shell block containing ``# build the project`` is a
    comment, and indexing it as a section heading would put a command's comment
    where a section title belongs and split the real section in half.
    """
    found: list[tuple[int, int, str, int]] = []
    in_fence = False
    for index, line in enumerate(lines):
        if _FENCE.match(line):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        atx = _ATX.match(line)
        if atx:
            found.append((index + 1, len(atx.group(1)), atx.group(2).strip(), index + 1))
            continue
        # Setext (Markdown) and reStructuredText underlines: the title is the
        # line above, which must be non-empty and not itself an underline.
        if index and (_SETEXT.match(line) or _RST_UNDERLINE.match(line)):
            title = lines[index - 1].strip()
            if not title or _FENCE.match(lines[index - 1]) or len(line.strip()) < len(title) // 2:
                continue
            if found and found[-1][0] == index:
                continue
            level = 1 if line.strip()[0] in "=#" else 2
            found.append((index, level, title, index + 1))
    return found
