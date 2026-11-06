"""Tool-loop workflow end to end with fakes: answer, approve, revise, reject."""

from __future__ import annotations

from pathlib import Path
from types import SimpleNamespace

from redsquirrel.agent.loop_workflow import build_tool_loop_workflow
from redsquirrel.agent.runner import INTERRUPT_KEY, MemoryCheckpointStore, Resume
from redsquirrel.config import GitSettings, Settings
from redsquirrel.llm.base import ModelTurn, ToolCall


class ScriptedModel:
    def __init__(self, *turns: ModelTurn) -> None:
        self.turns = list(turns)
        self.prompts: list[list] = []

    def chat(self, messages, tools, system=None, cancel=None, **options):
        self.prompts.append(list(messages))
        self.offered = [tool.name for tool in tools]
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
        return SimpleNamespace(applied_backup_dir="backup", files=[], summary="fix(a): x")


def _edit_turn(new: str) -> ModelTurn:
    return ModelTurn("", [ToolCall("e", "propose_change", {
        "rel_path": "a.cpp", "old_text": "x = 1", "new_text": new, "summary": "s"})])


def _setup(model):
    proposals, apply = FakeProposals(), FakeApply()
    files = SimpleNamespace(get_by_path=lambda repo, path: object())
    ctx_factory = lambda repo, root, rec: SimpleNamespace(
        repo_id=repo, root=root, files=files, proposals=None, conversation_id=None, recorder=None)
    deps = SimpleNamespace(settings=Settings(git=GitSettings(enabled=False)), llm=model, proposal_service=proposals,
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


def test_approved_step_lands_as_one_commit_on_an_llmgen_branch(tmp_path) -> None:
    import subprocess

    def git(*args):
        return subprocess.run(["git", *args], cwd=tmp_path, check=True, capture_output=True,
                              text=True).stdout.strip()
    git("init", "-q", "-b", "main")
    git("config", "user.name", "Test")
    git("config", "user.email", "test@example.invalid")
    (tmp_path / "a.cpp").write_text("int x = 1;\n")
    git("add", ".")
    git("commit", "-q", "-m", "init")

    class WritingApply(FakeApply):
        def apply(self, pid, root):
            (root / "a.cpp").write_text("int x = 2;\n")
            return SimpleNamespace(applied_backup_dir="backup", summary="fix(core): set x to 2",
                                   files=[SimpleNamespace(rel_path="a.cpp")])

    machine, state, proposals, _ = _setup(ScriptedModel(_edit_turn("x = 2")))
    apply = WritingApply()
    from redsquirrel.agent.loop_workflow import build_tool_loop_workflow
    files = SimpleNamespace(get_by_path=lambda repo, path: object())
    real = SimpleNamespace(
        settings=Settings(), llm=ScriptedModel(_edit_turn("x = 2")), proposal_service=proposals,
        tool_context_factory=lambda repo, root, rec: SimpleNamespace(
            repo_id=repo, root=root, files=files, proposals=None, conversation_id=None, recorder=None),
        recorder=None, cancel_token=None, emit=None)
    machine = build_tool_loop_workflow(real, apply, MemoryCheckpointStore(), tiers={"read", "edit"})
    state = {**state, "repo_root": str(tmp_path), "conversation_id": "conv42"}
    machine.invoke(state, thread_id="g")
    done = machine.invoke(Resume({"decision": "approve"}), thread_id="g")

    assert git("rev-parse", "--abbrev-ref", "HEAD") == "llmgen/change-x-conv42"
    assert git("log", "-1", "--pretty=%s") == "fix(core): set x to 2"
    assert done["applied_paths"] == ["a.cpp"] and done["commit"]
    assert git("log", "--oneline", "main").count("\n") == 0   # main untouched


PLAN = ('{"title": "set x", "concepts": ["config value"], '
        '"functions": [{"name": "x", "rel_path": "a.cpp", "why": "holds it"}], '
        '"steps": [{"goal": "set x to 2", "files": ["a.cpp"]}, {"goal": "set x to 3", "files": ["a.cpp"]}], '
        '"risks": []}')


def _plan_state(state):
    return {**state, "question": "please refactor x in a.cpp", "plan_changes": True}


def test_change_request_is_planned_then_applied_step_by_step() -> None:
    model = ScriptedModel(ModelTurn(PLAN, []), _edit_turn("x = 2"), _edit_turn("x = 3"))
    machine, state, _, apply = _setup(model)
    paused = machine.invoke(_plan_state(state), thread_id="p")
    review = paused[INTERRUPT_KEY][0]
    assert review["kind"] == "plan_approval" and len(review["plan"]["steps"]) == 2
    assert not apply.applied                                   # nothing before the plan is approved

    step1 = machine.invoke(Resume({"decision": "approve"}), thread_id="p")
    assert step1[INTERRUPT_KEY][0]["proposal_id"] == "p1"
    step2 = machine.invoke(Resume({"decision": "approve"}), thread_id="p")
    assert step2[INTERRUPT_KEY][0]["proposal_id"] == "p2" and apply.applied == ["p1"]
    done = machine.invoke(Resume({"decision": "approve"}), thread_id="p")
    assert apply.applied == ["p1", "p2"] and INTERRUPT_KEY not in done
    assert "set x to 2" in model.prompts[1][-1].content and "step 2 of 2" in model.prompts[2][-1].content


def test_plan_can_be_revised_or_rejected() -> None:
    model = ScriptedModel(ModelTurn(PLAN, []), ModelTurn(PLAN, []))
    machine, state, _, apply = _setup(model)
    machine.invoke(_plan_state(state), thread_id="r")
    again = machine.invoke(Resume({"decision": "revise", "note": "one step only"}), thread_id="r")
    assert again[INTERRUPT_KEY][0]["kind"] == "plan_approval"
    assert "one step only" in model.prompts[1][-1].content
    done = machine.invoke(Resume({"decision": "reject"}), thread_id="r")
    assert INTERRUPT_KEY not in done and not apply.applied


def test_a_reply_that_is_not_a_plan_is_shown_as_the_answer() -> None:
    machine, state, _, _ = _setup(ScriptedModel(ModelTurn("Which file do you mean?", [])))
    done = machine.invoke(_plan_state(state), thread_id="q")
    assert done["answer"] == "Which file do you mean?" and INTERRUPT_KEY not in done


def test_ask_mode_offers_no_edit_tools_build_mode_does() -> None:
    model = ScriptedModel(ModelTurn("read only", []), ModelTurn("may edit", []))
    machine, state, _, _ = _setup(model)
    machine.invoke({**state, "tool_tiers": ["read"]}, thread_id="ask")
    assert "propose_change" not in model.offered and "find_symbol" in model.offered
    machine.invoke({**state, "tool_tiers": ["read", "edit"]}, thread_id="build")
    assert "propose_change" in model.offered
