"""The tool catalogue: every tool declared once, vendor-neutral.

Each entry has the description the model reads, a JSON-schema for its
arguments, a risk tier and a cap on how much of its result goes back to the
model. Provider adapters translate ``ToolSchema`` to their own format; the host
decides which tiers a session may use, so a model is never even shown a tool it
is not allowed to call.
"""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

from redsquirrel.agent.tools import edit_tools, graph_tools, memory_tools, repo_tools, search_tools
from redsquirrel.llm.base import ToolSchema

READ = "read"
EDIT = "edit"
MEMORY = "memory"
"""Writing to memory: offered only when the user explicitly asks to remember something."""


@dataclass(frozen=True, slots=True)
class ToolSpec:
    name: str
    description: str
    parameters: dict[str, Any]
    tier: str
    fn: Callable[..., Any]
    max_result_chars: int = 6000

    def schema(self) -> ToolSchema:
        return ToolSchema(self.name, self.description, self.parameters)


def _params(required: list[str], **props: dict[str, Any]) -> dict[str, Any]:
    return {"type": "object", "properties": props, "required": required,
            "additionalProperties": False}


_STR = {"type": "string"}
_INT = {"type": "integer", "minimum": 1}
_QNAME = {"type": "string", "description": "Qualified name, e.g. ns::Class::method"}
_PATH = {"type": "string", "description": "Repository-relative path"}

CATALOG: tuple[ToolSpec, ...] = (
    ToolSpec("search_symbols", "Full-text search over class and function names and signatures. "
             "Start here when you do not know the exact name.",
             _params(["query"], query=_STR, limit=_INT), READ, search_tools.search_symbols),
    ToolSpec("find_symbol", "Exact lookup by qualified or simple name. Use when the user named a symbol.",
             _params(["name"], name=_STR), READ, search_tools.find_symbol),
    ToolSpec("search_text", "Literal text search across indexed files: strings, macros, log "
             "messages, error texts.", _params(["needle"], needle=_STR, limit=_INT), READ,
             search_tools.search_text),
    ToolSpec("grep_files", "Regular-expression search in files; returns only the matching snippets with "
             "a few lines around them. Pass paths to search specific files (e.g. the ones already in "
             "context) instead of the whole repository.",
             _params(["pattern"], pattern=_STR, paths={"type": "array", "items": _STR}, context_lines=_INT,
                     max_matches=_INT, ignore_case={"type": "boolean"}), READ,
             search_tools.grep_files, max_result_chars=10000),
    ToolSpec("read_file", "Read a line range of an indexed file. Read only the range you need; "
             "use file_outline first to find it.",
             _params(["rel_path"], rel_path=_PATH, start_line=_INT, end_line=_INT), READ,
             repo_tools.read_file, max_result_chars=12000),
    ToolSpec("file_outline", "Symbols declared in a file, with their line ranges.",
             _params(["rel_path"], rel_path=_PATH), READ, repo_tools.file_outline),
    ToolSpec("list_files", "List indexed files under a path prefix.",
             _params([], prefix=_STR, limit=_INT), READ, repo_tools.list_files),
    ToolSpec("callers_of", "Functions that call the named function (low-confidence edges filtered).",
             _params(["qualified_name"], qualified_name=_QNAME, limit=_INT), READ,
             graph_tools.callers_of),
    ToolSpec("callees_of", "Functions the named function calls.",
             _params(["qualified_name"], qualified_name=_QNAME, limit=_INT), READ,
             graph_tools.callees_of),
    ToolSpec("class_hierarchy", "Base and derived classes of a class.",
             _params(["qualified_name"], qualified_name=_QNAME, limit=_INT), READ,
             graph_tools.class_hierarchy),
    ToolSpec("include_graph", "What a file includes and what includes it.",
             _params(["rel_path"], rel_path=_PATH, limit=_INT), READ, graph_tools.include_graph),
    ToolSpec("impact_of_file", "What a change to this file could affect: dependent files and "
             "external callers.", _params(["rel_path"], rel_path=_PATH, limit=_INT), READ,
             graph_tools.impact_of_file),
    ToolSpec("repo_overview", "Overview of the whole repository: modules and how they include "
             "each other, most-called and most-calling functions, class hierarchies, entry points. "
             "Start here for questions about architecture or where things live.",
             _params([]), READ, graph_tools.repo_overview),
    ToolSpec("repo_stats", "Counts of indexed files, symbols and graph nodes.", _params([]), READ,
             repo_tools.repo_stats),
    ToolSpec("recall", "Facts, decisions and notes remembered for this repository and user. "
             "Entries marked stale describe a file that has changed since.",
             _params([], query=_STR, limit=_INT), READ, memory_tools.recall),
    ToolSpec("remember", "Store something the user asked you to remember. Use only for an "
             "explicit request, and store it in the user's own words.",
             _params(["content"], content=_STR,
                     kind={"type": "string", "enum": ["fact", "decision", "note", "preference"]},
                     scope={"type": "string", "enum": ["repository", "user"]},
                     source_path=_PATH), MEMORY, memory_tools.remember),
    ToolSpec("propose_change", "Propose an edit to one file by replacing one exact text span. "
             "Never applied directly: the user reviews the diff and approves or rejects it. "
             "old_text must occur exactly once in the file; read the file first.",
             _params(["rel_path", "old_text", "new_text", "summary"], rel_path=_PATH,
                     old_text=_STR, new_text=_STR,
                     summary={"type": "string", "description": "One-line commit message: "
                              "type(scope): summary, type one of feat|fix|refactor|test|docs|chore"}),
             EDIT,
             edit_tools.propose_change),
)


def tools_for(tiers: set[str]) -> dict[str, ToolSpec]:
    """The tools a session may use. Anything outside ``tiers`` is never offered."""
    return {spec.name: spec for spec in CATALOG if spec.tier in tiers}
