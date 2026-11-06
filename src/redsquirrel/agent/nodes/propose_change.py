"""Generate a proposed file and persist it as a DRAFT proposal.

Three things this node deliberately does NOT do: touch the file on disk, mark
the proposal approved, or retry silently when the model returns something
unusable. All three would erode the guarantee that a human decides.

The whole current file is sent, not excerpts, because the model must return the
complete new file for the diff to be meaningful. If the file does not fit the
context budget, the node refuses rather than sending a truncated original -
which would produce a diff that deletes everything past the cut.
"""

from __future__ import annotations

from collections.abc import Callable
from importlib import resources
from pathlib import Path

from redsquirrel.agent.state import AgentDeps, AgentState, state_to_bundle
from redsquirrel.changes.proposal_service import extract_code_block
from redsquirrel.ingest.scanner import decode_source
from redsquirrel.logging import get_logger
from redsquirrel.retrieval.context_builder import render_context
from redsquirrel.retrieval.slicer import safe_join

log = get_logger(__name__)

MAX_REVISIONS = 2


def make_propose_change(deps: AgentDeps) -> Callable[[AgentState], dict]:
    template = resources.files("redsquirrel.llm.prompts").joinpath("propose_change.md").read_text(
        encoding="utf-8"
    )

    def propose_change(state: AgentState) -> dict:
        rel_path = state.get("target_path") or _infer_target(state)
        if not rel_path:
            return {
                "answer": (
                    "I can draft this change, but I need to know which file to change. "
                    "Pin the file or name it in your request."
                ),
                "error": "no_target_file",
            }

        root = Path(state["repo_root"])
        original = decode_source(safe_join(root, rel_path).read_bytes())

        from redsquirrel.config import agent_runtime_limits

        limits = agent_runtime_limits(deps.settings)
        budget = limits.context_token_budget
        original_tokens = len(deps.llm.tokenize(original))
        if original_tokens > budget:
            return {
                "answer": (
                    f"`{rel_path}` is too large to rewrite safely within the current context "
                    f"budget ({original_tokens} tokens against a {budget} budget). "
                    "Narrow the change to a specific function and I will propose a targeted edit, "
                    "or raise `retrieval.context_token_budget` and the model's `num_ctx`."
                ),
                "error": "file_too_large",
            }

        instruction = state.get("change_instruction") or state["question"]
        note = state.get("revision_note")
        if note:
            instruction = f"{instruction}\n\nReviewer feedback on your previous attempt:\n{note}"

        bundle = state_to_bundle(state.get("context", {}))
        surrounding = render_context(bundle)
        prompt = template.format(rel_path=rel_path, original=original, instruction=instruction)
        if surrounding:
            prompt = f"{surrounding}\n\n{prompt}"

        completion = deps.llm.generate(
            prompt, cancel=getattr(deps, "cancel_token", None)
        )
        proposed = extract_code_block(completion.text)
        if proposed is None:
            # The prompt explicitly permits this: the model saying it needs more
            # context is a legitimate outcome, not a failure to paper over.
            return {"answer": completion.text.strip(), "error": "no_code_block"}

        from redsquirrel.agent.tools.diff_tools import DiffToolContext, create_proposal

        ctx = deps.tool_context_factory(state["repo_id"], root, deps.recorder)
        result = create_proposal(
            DiffToolContext(tools=ctx, proposals=deps.proposal_service,
                            conversation_id=state["conversation_id"]),  # type: ignore[arg-type]
            rel_path=rel_path,
            proposed_text=proposed,
            summary=state["question"][:200],
            rationale=completion.text.split("```")[0].strip()[:2000],
        )
        if result["lines_added"] == 0 and result["lines_removed"] == 0:
            return {
                "answer": "The model returned the file unchanged - no edit to review.",
                "error": "noop_proposal",
                "proposal_id": result["proposal_id"],
            }

        log.info("proposal %s: %s +%d/-%d", result["proposal_id"], rel_path,
                 result["lines_added"], result["lines_removed"])
        return {
            "proposal_id": result["proposal_id"],
            "target_path": rel_path,
            "proposal_diff": result,
            "revision_count": state.get("revision_count", 0) + 1,
        }

    return propose_change


def _infer_target(state: AgentState) -> str | None:
    """A single pinned file is an unambiguous target. More than one is not, and
    guessing would risk editing the wrong file."""
    pinned = state.get("pinned_paths", [])
    if len(pinned) == 1:
        return pinned[0]
    hits = state.get("symbol_hits", [])
    paths = {h["rel_path"] for h in hits[:3] if h.get("rel_path")}
    return paths.pop() if len(paths) == 1 else None
