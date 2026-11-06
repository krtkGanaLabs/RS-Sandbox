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
from redsquirrel.changes.git_workspace import GitRefused, GitWorkspace, commit_message, slug
from redsquirrel.domain.ids import ProposalId
from redsquirrel.errors import ApprovalRequired, ProposalStale
from redsquirrel.logging import get_logger

log = get_logger(__name__)


def make_apply_change(deps: AgentDeps, apply_service: object) -> Callable[[AgentState], dict]:
    def apply_change(state: AgentState) -> dict:
        pid = ProposalId(state["proposal_id"])
        root = Path(state["repo_root"])
        git_settings = deps.settings.git
        workspace = GitWorkspace(root) if git_settings.enabled else None
        if workspace is not None and not workspace.is_repository():
            workspace = None
        branch = ""
        if workspace is not None:
            try:
                branch = workspace.ensure_branch(
                    git_settings.branch_prefix
                    + slug(state.get("plan_title") or state.get("question", "")) + "-"
                    + str(state.get("conversation_id", ""))[:6])
            except GitRefused as exc:
                return {"answer": f"Not applied: {exc}", "error": "git_refused"}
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
        paths = [f.rel_path for f in proposal.files] or [state["target_path"]]
        commit = ""
        if workspace is not None and git_settings.commit_each_step:
            try:
                commit = workspace.commit(paths, commit_message(proposal.summary, paths))
            except GitRefused as exc:
                log.warning("applied but not committed: %s", exc)
        where = f" Committed {commit} on `{branch}`." if commit else ""
        return {
            "applied_paths": paths,
            "branch": branch,
            "commit": commit,
            "answer": (
                f"Applied to `{state['target_path']}` "
                f"(+{diff.get('lines_added', 0)}/-{diff.get('lines_removed', 0)}). "
                f"A backup of the original is in {proposal.applied_backup_dir}.{where} "
                f"The index is being refreshed."
            )
        }

    return apply_change
