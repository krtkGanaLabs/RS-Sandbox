"""Apply an approved proposal.

Reachable only from an APPROVE decision at the interrupt. The node itself does
no validation beyond routing - every guard (approval status, base-hash match,
backup) lives in ``changes.apply_service``, so there is exactly one place to
audit before trusting this system with a source tree.
"""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

from redsquirrel.agent.state import AgentDeps, AgentState
from redsquirrel.domain.ids import ProposalId
from redsquirrel.errors import ApprovalRequired, ProposalStale
from redsquirrel.logging import get_logger

log = get_logger(__name__)


def make_apply_change(deps: AgentDeps, apply_service: object) -> Callable[[AgentState], dict]:
    def apply_change(state: AgentState) -> dict:
        pid = ProposalId(state["proposal_id"])
        root = Path(state["repo_root"])
        try:
            apply_service.approve(pid)  # type: ignore[attr-defined]
            proposal = apply_service.apply(pid, root)  # type: ignore[attr-defined]
        except ProposalStale as exc:
            return {
                "answer": (
                    f"Not applied: {exc}. The proposal is now marked stale - ask me to "
                    "regenerate it against the current file."
                ),
                "error": "stale",
            }
        except ApprovalRequired as exc:  # pragma: no cover - defensive
            return {"answer": f"Not applied: {exc}", "error": "approval_required"}

        diff = state.get("proposal_diff", {})
        return {
            "answer": (
                f"Applied to `{state['target_path']}` "
                f"(+{diff.get('lines_added', 0)}/-{diff.get('lines_removed', 0)}). "
                f"A backup of the original is in {proposal.applied_backup_dir}. "
                f"Re-index the repository to keep the graph in step with the change."
            )
        }

    return apply_change
