"""Tool-loop workflow end to end with fakes: answer, approve, revise, reject."""

from __future__ import annotations

from pathlib import Path
from types import SimpleNamespace

from redsquirrel.agent.loop_workflow import build_tool_loop_workflow
from redsquirrel.agent.runner import INTERRUPT_KEY, MemoryCheckpointStore, Resume
from redsquirrel.config import Settings
from redsquirrel.llm.base import ModelTurn, ToolCall


class ScriptedModel:
    def __init__(self, *turns: ModelTurn) -> None:
        self.turns = list(turns)
        self.prompts: list[list] = []

    def chat(self, messages, tools, system=None, cancel=None, **options):
        self.prompts.append(list(messages))
        return self.turns.pop(0)


class FakeProposals:
    def __init__(self) -> None:
        self.rejected: list[str] = []
        self.created = 0

    def read_original(self, root, rel_path):
        return "int x = 1;\n", "sha"

    def create(self, **kwargs):
        self.created += 1
        diff = SimpleNamespace(lines_added=1, lines_removed=1, unified="-1\n+2")
        return SimpleNamespace(id=f"p{self.created}", status=SimpleNamespace(value="draft"),
                               diffs=[diff])

    def reject(self, pid):
        self.rejected.append(str(pid))


class FakeApply:
    def __init__(self) -> None:
        self.applied: list[str] = []

    def approve(self, pid):
        pass

    def apply(self, pid, root):
        self.applied.append(str(pid))
        return SimpleNamespace(applied_backup_dir="backup")


def _edit_turn(new: str) -> ModelTurn:
    return ModelTurn("", [ToolCall("e", "propose_change", {
        "rel_path": "a.cpp", "old_text": "x = 1", "new_text": new, "summary": "s"})])


def _setup(model):
    proposals, apply = FakeProposals(), FakeApply()
    files = SimpleNamespace(get_by_path=lambda repo, path: object())
    ctx_factory = lambda repo, root, rec: SimpleNamespace(
        repo_id=repo, root=root, files=files, proposals=None, conversation_id=None, recorder=None)
    deps = SimpleNamespace(settings=Settings(), llm=model, proposal_service=proposals,
                           tool_context_factory=ctx_factory, recorder=None, cancel_token=None,
                           emit=None)
    machine = build_tool_loop_workflow(deps, apply, MemoryCheckpointStore(), tiers={"read", "edit"})
    state = {"question": "change x", "repo_id": "r", "repo_root": str(Path(".")),
             "conversation_id": "c", "history": []}
    return machine, state, proposals, apply


def test_plain_answer_ends_without_approval() -> None:
    machine, state, _, apply = _setup(ScriptedModel(ModelTurn("x is 1", [])))
    result = machine.invoke(state, thread_id="t")
    assert result["answer"] == "x is 1" and INTERRUPT_KEY not in result and not apply.applied


def test_edit_waits_for_approval_then_applies() -> None:
    machine, state, _, apply = _setup(ScriptedModel(_edit_turn("x = 2")))
    paused = machine.invoke(state, thread_id="t")
    assert paused[INTERRUPT_KEY][0]["proposal_id"] == "p1" and not apply.applied
    done = machine.invoke(Resume({"decision": "approve"}), thread_id="t")
    assert apply.applied == ["p1"] and "Applied" in done["answer"]


def test_revise_rejects_the_old_proposal_and_passes_the_note() -> None:
    model = ScriptedModel(_edit_turn("x = 2"), _edit_turn("x = 3"))
    machine, state, proposals, _ = _setup(model)
    machine.invoke(state, thread_id="t")
    again = machine.invoke(Resume({"decision": "revise", "note": "use 3"}), thread_id="t")
    assert again[INTERRUPT_KEY][0]["proposal_id"] == "p2" and proposals.rejected == ["p1"]
    assert "use 3" in model.prompts[-1][-1].content


def test_reject_writes_nothing() -> None:
    machine, state, proposals, apply = _setup(ScriptedModel(_edit_turn("x = 2")))
    machine.invoke(state, thread_id="t")
    done = machine.invoke(Resume({"decision": "reject"}), thread_id="t")
    assert not apply.applied and "rejected" in done["answer"].lower()
