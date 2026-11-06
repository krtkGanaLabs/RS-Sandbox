"""Change proposals. The LLM writes these; it never writes source files."""

from __future__ import annotations

from dataclasses import dataclass, field
from datetime import datetime
from enum import Enum

from redsquirrel.domain.ids import ConversationId, MessageId, ProposalId, RepoId


class ProposalStatus(str, Enum):
    DRAFT = "draft"
    APPROVED = "approved"
    REJECTED = "rejected"
    APPLIED = "applied"
    STALE = "stale"
    """The file on disk changed after the proposal was generated. Applying is
    refused; the proposal must be regenerated against current content."""


@dataclass(slots=True)
class ProposedFile:
    rel_path: str
    original_text: str
    proposed_text: str
    base_sha256: str
    """Hash of ``original_text`` at generation time. Re-checked immediately before
    apply; a mismatch marks the proposal STALE instead of clobbering the file."""


@dataclass(slots=True)
class DiffHunk:
    old_start: int
    old_count: int
    new_start: int
    new_count: int
    lines: list[str] = field(default_factory=list)
    """Unified-diff lines including their leading ' ', '-' or '+'."""
    spans: list[list[tuple[int, int, str]]] = field(default_factory=list)
    """Per line in ``lines``: ``(start, end, kind)`` character spans over the text
    after the marker. Kinds: the syntax kinds from ``ingest.highlight`` plus
    ``add_strong`` / ``remove_strong`` for the words that changed."""


@dataclass(slots=True)
class FileDiff:
    rel_path: str
    hunks: list[DiffHunk] = field(default_factory=list)
    lines_added: int = 0
    lines_removed: int = 0
    unified: str = ""
    is_binary: bool = False


@dataclass(slots=True)
class ChangeProposal:
    id: ProposalId
    repo_id: RepoId
    conversation_id: ConversationId
    message_id: MessageId | None
    summary: str
    rationale: str
    files: list[ProposedFile] = field(default_factory=list)
    diffs: list[FileDiff] = field(default_factory=list)
    status: ProposalStatus = ProposalStatus.DRAFT
    created_at: datetime | None = None
    decided_at: datetime | None = None
    applied_backup_dir: str | None = None
