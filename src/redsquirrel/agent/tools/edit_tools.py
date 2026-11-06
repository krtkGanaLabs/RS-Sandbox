"""Edit tools. They never write: an edit becomes a proposal that a person reviews.

The model sends a replacement of one exact text span rather than the whole file.
That keeps output tokens proportional to the change, and an ``old_text`` that
does not match exactly once is refused instead of guessed at.
"""

from __future__ import annotations

from typing import Any

from redsquirrel.agent.tools.base import ToolContext, tool_step
from redsquirrel.agent.tools.diff_tools import DiffToolContext, create_proposal


class EditRefused(ValueError):
    """The edit could not be turned into a proposal; the message says why."""


@tool_step("propose_change")
def propose_change(ctx: ToolContext, rel_path: str, old_text: str, new_text: str,
                   summary: str) -> dict[str, Any]:
    if ctx.proposals is None or ctx.conversation_id is None:
        raise EditRefused("edits are not enabled in this session")
    if ctx.files.get_by_path(ctx.repo_id, rel_path) is None:
        raise EditRefused(f"{rel_path} is not an indexed file")
    original, _ = ctx.proposals.read_original(ctx.root, rel_path)
    matches = original.count(old_text) if old_text else 0
    if matches != 1:
        raise EditRefused(f"old_text must occur exactly once in {rel_path}; found {matches}. "
                          "Read the file again and copy the span exactly.")
    if old_text == new_text:
        raise EditRefused("new_text is identical to old_text; there is nothing to change")
    return create_proposal(
        DiffToolContext(tools=ctx, proposals=ctx.proposals, conversation_id=ctx.conversation_id),
        rel_path=rel_path, proposed_text=original.replace(old_text, new_text, 1), summary=summary,
    )
