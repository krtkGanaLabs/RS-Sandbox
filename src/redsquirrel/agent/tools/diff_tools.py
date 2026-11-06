"""Change proposal tools.

These are the only tools with a write path, and even that write goes to SQLite,
never to a source file. Applying is deliberately NOT a tool: it lives in
``changes.apply_service`` behind an explicit human approval, so no reachable
agent path can put bytes on disk.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from redsquirrel.agent.tools.base import ToolContext, tool_step
from redsquirrel.changes.proposal_service import ProposalService
from redsquirrel.domain.ids import ConversationId


@dataclass(slots=True)
class DiffToolContext:
    """Extends ToolContext for the change path only, so read-only tools cannot
    accidentally acquire a proposal writer."""

    tools: ToolContext
    proposals: ProposalService
    conversation_id: ConversationId


@tool_step("preview_change")
def preview_change(ctx: ToolContext, rel_path: str, proposed_text: str) -> dict[str, Any]:
    """Diff proposed content against the current file without saving anything.

    Used by the agent to check its own output before committing to a proposal -
    a no-op diff means the model produced an unchanged file, which is worth
    catching before it reaches the user as an empty review.
    """
    from redsquirrel.changes.differ import make_diff
    from redsquirrel.ingest.scanner import decode_source
    from redsquirrel.retrieval.slicer import safe_join

    original = decode_source(safe_join(ctx.root, rel_path).read_bytes())
    diff = make_diff(rel_path, original, proposed_text)
    return {
        "rel_path": rel_path, "lines_added": diff.lines_added,
        "lines_removed": diff.lines_removed, "unified": diff.unified,
        "is_noop": diff.lines_added == 0 and diff.lines_removed == 0,
    }


def create_proposal(
    dctx: DiffToolContext, rel_path: str, proposed_text: str, summary: str, rationale: str = ""
) -> dict[str, Any]:
    """Persist a change proposal in DRAFT status and return its diff."""
    proposal = dctx.proposals.create(
        repo_id=dctx.tools.repo_id, conversation_id=dctx.conversation_id,
        root=dctx.tools.root, rel_path=rel_path, proposed_text=proposed_text,
        summary=summary, rationale=rationale,
    )
    diff = proposal.diffs[0]
    return {
        "proposal_id": proposal.id, "rel_path": rel_path, "status": proposal.status.value,
        "lines_added": diff.lines_added, "lines_removed": diff.lines_removed,
        "unified": diff.unified,
    }
