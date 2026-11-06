"""Produce the answer from the bounded context."""

from __future__ import annotations

from collections.abc import Callable
from importlib import resources

from redsquirrel.agent.state import AgentDeps, AgentState, state_to_bundle
from redsquirrel.llm.base import Completion
from redsquirrel.logging import get_logger
from redsquirrel.retrieval.context_builder import render_context

log = get_logger(__name__)

MAX_HISTORY_TURNS = 4


def make_answer(deps: AgentDeps) -> Callable[[AgentState], dict]:
    system = resources.files("redsquirrel.llm.prompts").joinpath("system_answer.md").read_text(
        encoding="utf-8"
    )

    def answer(state: AgentState) -> dict:
        bundle = state_to_bundle(state.get("context", {}))
        prompt_parts: list[str] = []

        history = state.get("history", [])[-MAX_HISTORY_TURNS:]
        if history:
            prompt_parts.append("## Earlier in this conversation")
            for turn in history:
                prompt_parts.append(f"{turn['role']}: {turn['content'][:600]}")
            prompt_parts.append("")

        context_block = render_context(bundle)
        if context_block:
            prompt_parts.append(context_block)
        else:
            prompt_parts.append(
                "## Source excerpts\n_No matching code was found in the index for this question._"
            )

        prompt_parts.append("## Question")
        prompt_parts.append(state["question"])

        prompt = "\n".join(prompt_parts)

        def run() -> Completion:
            """One generation, streamed or not.

            The only difference the streaming path makes to the graph is where
            the text arrives from; the node still returns one finished answer, so
            everything downstream - the trace, the citations, the checkpoint - is
            identical either way. That is deliberate: a streamed run and a
            blocking run must not be able to disagree about what was said.
            """
            if deps.emit is None:
                return deps.llm.generate(
                    prompt, system=system,
                    cancel=getattr(deps, "cancel_token", None)
                )

            from redsquirrel.agent.events import TOKEN

            parts: list[str] = []
            stats: dict[str, int] = {}
            for token in deps.llm.stream(
                prompt,
                system=system,
                stats=stats,
                cancel=getattr(deps, "cancel_token", None),
            ):
                parts.append(token)
                deps.emit({"type": TOKEN, "text": token})
            return Completion(
                text="".join(parts),
                prompt_eval_count=stats.get("prompt_eval_count", 0),
                eval_count=stats.get("eval_count", 0),
                total_duration_ns=stats.get("total_duration_ns", 0),
            )

        step = deps.recorder.step("llm", "answer", {"prompt_chars": len(prompt)}) if deps.recorder else None
        if step:
            with step:
                completion = run()
                step.result({"chars": len(completion.text), "eval_count": completion.eval_count,
                             "streamed": deps.emit is not None})
        else:
            completion = run()

        return {"answer": completion.text.strip()}

    return answer
