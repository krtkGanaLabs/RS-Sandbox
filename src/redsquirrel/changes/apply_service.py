"""The one component in the system that writes to the user's source tree.

Every guard lives here so that "the LLM never silently modifies source files" is
a property of a single, auditable module rather than a convention spread across
the codebase:

* Applying requires status APPROVED. A DRAFT proposal cannot be applied, which
  means no agent path can reach disk without a human decision having been
  recorded first.
* The on-disk content is re-hashed immediately before writing and compared to
  the proposal's ``base_sha256``. If the file moved on since the proposal was
  generated, the proposal is marked STALE and nothing is written.
* Every applied file is copied to a timestamped backup directory first, so an
  unwanted change is recoverable without relying on the user having committed.
  The backup mirrors the repository's directory structure rather than flattening
  to basenames: ``src/render/util.cpp`` and ``src/audio/util.cpp`` are one
  proposal away from each other on any real tree, and a flat backup would keep
  only the second while reverting both to it.
"""

from __future__ import annotations

import shutil
from datetime import UTC, datetime
from pathlib import Path

from redsquirrel.domain.ids import ProposalId
from redsquirrel.domain.proposals import ChangeProposal, ProposalStatus
from redsquirrel.errors import ApprovalRequired, ProposalStale
from redsquirrel.logging import get_logger
from redsquirrel.retrieval.slicer import safe_join
from redsquirrel.storage.repositories.proposal_repo import ProposalDao
from redsquirrel.changes.proposal_service import sha256_text
from redsquirrel.ingest.scanner import decode_source

log = get_logger(__name__)


class ApplyService:
    def __init__(self, proposals: ProposalDao, backup_root: Path) -> None:
        self.proposals = proposals
        self.backup_root = backup_root

    def approve(self, pid: ProposalId) -> ChangeProposal:
        proposal = self._load(pid)
        self.proposals.set_status(pid, ProposalStatus.APPROVED)
        proposal.status = ProposalStatus.APPROVED
        return proposal

    def apply(self, pid: ProposalId, root: Path) -> ChangeProposal:
        proposal = self._load(pid)
        if proposal.status is not ProposalStatus.APPROVED:
            raise ApprovalRequired(
                f"proposal {pid} is {proposal.status.value}; only an approved proposal can be applied"
            )

        targets: list[tuple[str, Path, str]] = []
        for pf in proposal.files:
            path = safe_join(root, pf.rel_path)
            current = decode_source(path.read_bytes()) if path.exists() else ""
            if sha256_text(current) != pf.base_sha256:
                self.proposals.set_status(pid, ProposalStatus.STALE)
                raise ProposalStale(
                    f"{pf.rel_path} changed on disk after this proposal was generated. "
                    "Regenerate it against the current file."
                )
            targets.append((pf.rel_path, path, pf.proposed_text))

        backup_dir = self._backup_dir(pid)
        backup_dir.mkdir(parents=True, exist_ok=True)
        for rel_path, path, _ in targets:
            if path.exists():
                # Keyed by relative path, not basename. safe_join re-verifies
                # containment so a crafted rel_path cannot write outside the
                # backup directory either.
                dest = safe_join(backup_dir, rel_path)
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, dest)

        for _, path, text in targets:
            # newline='' equivalent: write bytes so CRLF in the proposed text is
            # preserved verbatim. Rewriting line endings on an MSVC tree would
            # show up as a whole-file diff in the user's next commit.
            path.write_bytes(text.encode("utf-8"))

        self.proposals.set_status(pid, ProposalStatus.APPLIED, backup_dir=str(backup_dir))
        proposal.status = ProposalStatus.APPLIED
        proposal.applied_backup_dir = str(backup_dir)
        log.info("applied proposal %s (%d file(s)); backup at %s", pid, len(targets), backup_dir)
        return proposal

    def revert(self, pid: ProposalId, root: Path) -> None:
        """Restore every file this proposal overwrote.

        A missing backup is reported rather than skipped in silence: it means
        either that the file did not exist before the change (nothing to restore
        - the proposal created it, and removing it is a decision for the caller)
        or that the backup directory has been tampered with. Both are worth
        seeing in the log, and neither should abort a revert half-way through
        the other files.
        """
        proposal = self._load(pid)
        if not proposal.applied_backup_dir:
            raise ProposalStale(f"proposal {pid} has no backup to revert to")
        backup = Path(proposal.applied_backup_dir)
        restored = 0
        for pf in proposal.files:
            src = safe_join(backup, pf.rel_path)
            if not src.exists():
                # Proposals applied before backups mirrored the tree kept a flat
                # basename. Fall back so an in-flight proposal stays revertable.
                legacy = backup / Path(pf.rel_path).name
                src = legacy if legacy.exists() else src
            if src.exists():
                shutil.copy2(src, safe_join(root, pf.rel_path))
                restored += 1
            else:
                log.warning("revert %s: no backup for %s; leaving it as applied",
                            pid, pf.rel_path)
        log.info("reverted proposal %s (%d of %d file(s))",
                 pid, restored, len(proposal.files))
        self.proposals.set_status(pid, ProposalStatus.REJECTED)

    def _backup_dir(self, pid: ProposalId) -> Path:
        stamp = datetime.now(UTC).strftime("%Y%m%d-%H%M%S")
        return self.backup_root / f"{stamp}-{pid[:8]}"

    def _load(self, pid: ProposalId) -> ChangeProposal:
        proposal = self.proposals.get(pid)
        if proposal is None:
            raise KeyError(f"unknown proposal {pid}")
        return proposal
