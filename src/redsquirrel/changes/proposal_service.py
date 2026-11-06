"""Generate change proposals. Writes to the database, never to source files."""

from __future__ import annotations

import hashlib
import re
import uuid
from pathlib import Path

from redsquirrel.domain.ids import ConversationId, ProposalId, RepoId
from redsquirrel.domain.proposals import ChangeProposal, ProposalStatus, ProposedFile
from redsquirrel.changes.differ import diff_proposal
from redsquirrel.errors import PathEscapesRepository
from redsquirrel.ingest.scanner import decode_source
from redsquirrel.logging import get_logger
from redsquirrel.retrieval.slicer import safe_join
from redsquirrel.storage.repositories.proposal_repo import ProposalDao
from redsquirrel.storage.repositories._common import now

log = get_logger(__name__)

_FENCE = re.compile(r"```(?:cpp|c\+\+|c|h|hpp)?\s*\n(.*?)```", re.DOTALL | re.IGNORECASE)


def extract_code_block(text: str) -> str | None:
    """Pull the single fenced block out of a model response.

    Returns None when the model declined to produce code, which the propose
    prompt explicitly allows. A None result is a legitimate outcome - the model
    saying it needs more context - not an error to retry blindly.
    """
    matches = _FENCE.findall(text)
    if not matches:
        return None
    # If the model emitted several blocks despite instructions, the longest is
    # almost always the file and the others are illustrative fragments.
    return max(matches, key=len).rstrip("\n")


_LABELLED = re.compile(
    r"^[ \t]*(?:#{1,6}[ \t]*|//[ \t]*)?(?:FILE[: \t]+)?"
    r"([\w./\\+-]+\.(?:c|cc|cpp|cxx|h|hh|hpp|hxx|inl))[ \t]*:?[ \t]*\r?\n"
    r"[ \t]*```(?:cpp|c\+\+|c|h|hpp)?[ \t]*\r?\n(.*?)```",
    re.DOTALL | re.IGNORECASE | re.MULTILINE,
)


def extract_labelled_blocks(text: str) -> dict[str, str]:
    """Pull ``path`` -> ``content`` out of a multi-file response.

    A change that spans a header and its source is the normal case in C++, not
    an advanced one: adding a method to a .cpp without declaring it in the .h
    produces a file that does not compile. So the model is asked to label each
    block with the path it belongs to, and only labelled blocks are accepted -
    an unlabelled block cannot be attributed to a file, and guessing which file
    the model meant is how the wrong file gets overwritten.

    Later blocks win, so a model that restates a file keeps its final version.
    """
    found: dict[str, str] = {}
    for rel_path, body in _LABELLED.findall(text):
        found[rel_path.replace("\\", "/").lstrip("./")] = body.rstrip("\n")
    return found


def sha256_text(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


class ProposalService:
    def __init__(self, proposals: ProposalDao, store_original: bool = True) -> None:
        self.proposals = proposals
        self.store_original = store_original
        """Keeping the pre-change content is what makes a side-by-side diff
        possible. With it off, only the unified diff is stored and the original
        pane is reconstructed from disk at review time - which is safe because
        the base hash detects any drift."""

    def read_original(self, root: Path, rel_path: str) -> tuple[str, str]:
        """Returns (text, sha256). Raises if the path escapes the repository."""
        path = safe_join(root, rel_path)
        text = decode_source(path.read_bytes())
        return text, sha256_text(text)

    def create_many(
        self,
        repo_id: RepoId,
        conversation_id: ConversationId,
        root: Path,
        proposed: dict[str, str],
        summary: str,
        rationale: str = "",
        message_id: str | None = None,
    ) -> ChangeProposal:
        """One proposal covering several files, reviewed and applied together.

        Atomicity is the point. A header and its source are one change: applying
        the .cpp without the .h leaves the tree not merely wrong but unbuildable,
        and two separate proposals can be approved individually. ``apply``
        already re-hashes every file before writing any of them, so one stale
        file refuses the whole set.

        ``proposed`` is ordered as given; the diff order follows it.
        """
        if not proposed:
            raise ValueError("a proposal must cover at least one file")

        # A model asked to change two files routinely returns one of them
        # byte-identical. Carrying it into the proposal means apply() backs it up
        # and rewrites it with the same bytes, which bumps its mtime and makes
        # the next incremental index re-parse a file that did not change. The
        # tool should not touch a file it has no reason to touch.
        loaded = {rel: self.read_original(root, rel) for rel in proposed}
        changed = {rel: text for rel, text in proposed.items()
                   if text != loaded[rel][0]}
        # If every file came back identical the proposal is still created, so the
        # caller can report "nothing to review" from a real object with zero
        # diffs rather than from an exception.
        effective = changed or proposed

        files: list[ProposedFile] = []
        diff_source: list[ProposedFile] = []
        for rel_path, proposed_text in effective.items():
            original, base_sha = loaded[rel_path]
            files.append(ProposedFile(
                rel_path=rel_path,
                original_text=original if self.store_original else "",
                proposed_text=proposed_text, base_sha256=base_sha,
            ))
            diff_source.append(ProposedFile(
                rel_path=rel_path, original_text=original,
                proposed_text=proposed_text, base_sha256=base_sha,
            ))
        skipped = [rel for rel in proposed if rel not in effective]
        if skipped:
            log.info("unchanged, left alone: %s", ", ".join(skipped))

        proposal = ChangeProposal(
            id=ProposalId(uuid.uuid4().hex),
            repo_id=repo_id,
            conversation_id=conversation_id,
            message_id=message_id,  # type: ignore[arg-type]
            summary=summary,
            rationale=rationale,
            files=files,
            diffs=diff_proposal(diff_source),
            status=ProposalStatus.DRAFT,
            created_at=now(),
        )
        self.proposals.save(proposal)
        log.info(
            "proposal %s over %d file(s): +%d/-%d",
            proposal.id, len(files),
            sum(d.lines_added for d in proposal.diffs),
            sum(d.lines_removed for d in proposal.diffs),
        )
        return proposal

    def create(
        self,
        repo_id: RepoId,
        conversation_id: ConversationId,
        root: Path,
        rel_path: str,
        proposed_text: str,
        summary: str,
        rationale: str = "",
        message_id: str | None = None,
    ) -> ChangeProposal:
        original, base_sha = self.read_original(root, rel_path)
        files = [
            ProposedFile(
                rel_path=rel_path,
                original_text=original if self.store_original else "",
                proposed_text=proposed_text, base_sha256=base_sha,
            )
        ]
        # The diff is always computed from the real original, whether or not it
        # is then persisted.
        diff_source = [ProposedFile(rel_path=rel_path, original_text=original,
                                    proposed_text=proposed_text, base_sha256=base_sha)]
        proposal = ChangeProposal(
            id=ProposalId(uuid.uuid4().hex),
            repo_id=repo_id,
            conversation_id=conversation_id,
            message_id=message_id,  # type: ignore[arg-type]
            summary=summary,
            rationale=rationale,
            files=files,
            diffs=diff_proposal(diff_source),
            status=ProposalStatus.DRAFT,
            created_at=now(),
        )
        self.proposals.save(proposal)
        log.info(
            "proposal %s for %s: +%d/-%d",
            proposal.id, rel_path, proposal.diffs[0].lines_added, proposal.diffs[0].lines_removed,
        )
        return proposal

    def get(self, pid: ProposalId) -> ChangeProposal | None:
        return self.proposals.get(pid)

    def reject(self, pid: ProposalId) -> None:
        self.proposals.set_status(pid, ProposalStatus.REJECTED)
