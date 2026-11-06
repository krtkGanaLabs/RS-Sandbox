"""Deterministic identifiers.

IDs are content-derived rather than autoincrement so that re-indexing the same
repository produces the same ids for the same entities every time,
which makes incremental re-index an upsert instead of a diff-and-patch problem.
"""

from __future__ import annotations

import hashlib
from typing import NewType

RepoId = NewType("RepoId", str)
FileId = NewType("FileId", str)
SymbolId = NewType("SymbolId", str)
ConversationId = NewType("ConversationId", str)
MessageId = NewType("MessageId", str)
ProposalId = NewType("ProposalId", str)
RunId = NewType("RunId", str)


def _digest(*parts: str, length: int = 24) -> str:
    h = hashlib.blake2b(digest_size=32)
    for part in parts:
        h.update(part.encode("utf-8"))
        h.update(b"\x1f")
    return h.hexdigest()[:length]


def repo_id(root_path: str) -> RepoId:
    """Identity of a repository is its normalised absolute root path."""
    return RepoId(_digest("repo", normalise_path(root_path)))


def file_id(repo: RepoId, rel_path: str) -> FileId:
    """Identity of a file is (repo, path). Content changes do not change the id."""
    return FileId(_digest("file", repo, normalise_path(rel_path)))


def symbol_id(file: FileId, qualified_name: str, kind: str, start_line: int) -> SymbolId:
    """Start line is part of the key so overloads in one file stay distinct."""
    return SymbolId(_digest("sym", file, qualified_name, kind, str(start_line)))


def normalise_path(path: str) -> str:
    """Canonical path form used for every id and every stored path.

    Windows is a first-class target, so paths are lower-cased and separators are
    normalised to ``/``. Without this, ``Src\\Foo.cpp`` and ``src/foo.cpp`` become
    two different nodes for one file.
    """
    return path.replace("\\", "/").strip("/").lower()
