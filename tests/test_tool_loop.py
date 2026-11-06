"""The tool loop against a scripted model: no key, no network, no tokens."""

from __future__ import annotations

from types import SimpleNamespace

from redsquirrel.agent.tool_loop import LoopLimits, run_tool_loop
from redsquirrel.agent.tools.catalog import EDIT, READ, ToolSpec
from redsquirrel.llm.base import ChatMessage, ModelTurn, ToolCall


class ScriptedModel:
    """Returns the given turns in order and records what it was shown."""

    def __init__(self, *turns: ModelTurn) -> None:
        self.turns = list(turns)
        self.seen: list[tuple[list[ChatMessage], list]] = []

    def chat(self, messages, tools, system=None, cancel=None, **options):
        self.seen.append((list(messages), list(tools)))
        return self.turns.pop(0)


def _call(tool, **arguments):
    return ModelTurn("", [ToolCall(f"id-{tool}-{len(arguments)}", tool, arguments)])


def _tools(counter):
    def lookup(ctx, name):
        counter.append(name)
        return {"rel_path": "foo.cpp", "line": 3, "name": name}

    def propose(ctx, rel_path, old_text, new_text, summary):
        return {"proposal_id": "p-1", "status": "awaiting_approval"}

    return {
        "find_symbol": ToolSpec("find_symbol", "d", {}, READ, lookup),
        "big": ToolSpec("big", "d", {}, READ, lambda ctx: "x" * 500, max_result_chars=100),
        "propose_change": ToolSpec("propose_change", "d", {}, EDIT, propose),
    }


CTX = SimpleNamespace()


def test_answers_after_tool_calls_and_caches_identical_calls() -> None:
    calls: list[str] = []
    model = ScriptedModel(_call("find_symbol", name="Foo"), _call("find_symbol", name="Foo"),
                          ModelTurn("Foo is in foo.cpp:3", []))
    result = run_tool_loop(model, "sys", [ChatMessage("user", "where is Foo?")], _tools(calls), CTX)
    assert result.answer == "Foo is in foo.cpp:3" and result.rounds == 3
    assert calls == ["Foo"]            # the second identical call came from the cache


def test_unknown_tool_and_bad_arguments_go_back_to_the_model_as_errors() -> None:
    model = ScriptedModel(_call("nope"), _call("find_symbol", wrong=1), ModelTurn("done", []))
    result = run_tool_loop(model, "sys", [ChatMessage("user", "q")], _tools([]), CTX)
    assert [c["error"] for c in result.tool_calls] == [True, True]
    assert result.answer == "done"


def test_results_are_truncated_before_the_model_sees_them() -> None:
    model = ScriptedModel(_call("big"), ModelTurn("ok", []))
    run_tool_loop(model, "sys", [ChatMessage("user", "q")], _tools([]), CTX)
    tool_message = model.seen[1][0][-1]
    assert len(tool_message.content) < 200 and "truncated" in tool_message.content


def test_an_edit_stops_the_loop_with_a_proposal_for_approval() -> None:
    model = ScriptedModel(_call("propose_change", rel_path="a", old_text="x", new_text="y", summary="s"))
    result = run_tool_loop(model, "sys", [ChatMessage("user", "fix it")], _tools([]), CTX)
    assert result.proposal["proposal_id"] == "p-1" and result.rounds == 1


def test_budget_ends_with_a_final_answer_and_no_tools_offered() -> None:
    model = ScriptedModel(_call("find_symbol", name="A"), _call("find_symbol", name="B"),
                          ModelTurn("best effort", []))
    result = run_tool_loop(model, "sys", [ChatMessage("user", "q")], _tools([]), CTX,
                           limits=LoopLimits(max_rounds=2))
    assert result.stopped_by_limit and result.answer == "best effort"
    assert model.seen[-1][1] == []     # no tools on the final turn


def test_an_agent_backend_runs_its_own_loop_but_the_host_runs_the_tools() -> None:
    class AgentBackend:
        def run_loop(self, messages, tools, execute, system=None, max_calls=30, cancel=None):
            self.offered = [t.name for t in tools]
            first = execute(ToolCall("1", "find_symbol", {"name": "Foo"}))
            edit = execute(ToolCall("2", "propose_change", {"rel_path": "a", "old_text": "x",
                                                            "new_text": "y", "summary": "s"}))
            after = execute(ToolCall("3", "find_symbol", {"name": "Bar"}))
            self.results = (first, edit, after)
            return ModelTurn("summary", [])

    calls: list[str] = []
    backend = AgentBackend()
    result = run_tool_loop(backend, "sys", [ChatMessage("user", "q")], _tools(calls), CTX)
    assert calls == ["Foo"] and result.proposal["proposal_id"] == "p-1"
    assert backend.results[2][1] is True          # no more tools once a proposal is waiting
    assert result.answer == "summary"
