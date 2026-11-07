"""The agent state machine: routing, step limit, and suspend/resume across restarts."""

from __future__ import annotations

import pytest

from redsquirrel.agent.runner import (
    END, INTERRUPT_KEY, PENDING_KEY, Resume, RunCancelled, SqliteCheckpointStore, StateMachine, StepLimitExceeded,
    interrupt,
)
from redsquirrel.llm.base import CancelToken


def _approval_machine(store) -> StateMachine:
    machine = StateMachine(start="propose", checkpoints=store)
    machine.node("propose", lambda s: {"proposal": "diff", "runs": s.get("runs", 0) + 1})
    machine.node("approve", lambda s: {"decision": interrupt({"proposal": s["proposal"]})})
    machine.node("apply", lambda s: {"applied": True})
    machine.node("finalize", lambda s: {"applied": False})
    machine.edge("propose", "approve")
    machine.route("approve", lambda s: s["decision"], {"approve": "apply", "reject": "finalize",
                                                        "revise": "propose"})
    machine.edge("apply", END).edge("finalize", END)
    return machine.validate()


def test_interrupt_suspends_and_resume_survives_a_new_machine(tmp_path) -> None:
    path = tmp_path / "checkpoints.db"
    first = _approval_machine(SqliteCheckpointStore(path)).invoke({}, thread_id="t1")
    assert first[INTERRUPT_KEY] == [{"proposal": "diff"}]

    # A fresh machine and store, as after an application restart.
    store = SqliteCheckpointStore(path)
    done = _approval_machine(store).invoke(Resume("approve"), thread_id="t1")
    assert done["applied"] is True and done["runs"] == 1
    assert store.load("t1") is None  # finished runs leave nothing behind


def test_revise_loops_back_and_interrupts_again(tmp_path) -> None:
    store = SqliteCheckpointStore(tmp_path / "c.db")
    machine = _approval_machine(store)
    machine.invoke({}, thread_id="t2")
    again = machine.invoke(Resume("revise"), thread_id="t2")
    assert INTERRUPT_KEY in again and again["runs"] == 2


def test_step_limit_stops_a_routing_loop() -> None:
    machine = StateMachine(start="a").node("a", lambda s: None).edge("a", "a").validate()
    with pytest.raises(StepLimitExceeded):
        machine.invoke({}, thread_id="loop", max_steps=5)


def test_validate_rejects_unknown_targets() -> None:
    machine = StateMachine(start="a").node("a", lambda s: None).edge("a", "missing")
    with pytest.raises(ValueError):
        machine.validate()


def test_cancel_stops_between_steps_and_drops_the_suspended_run(tmp_path) -> None:
    store = SqliteCheckpointStore(tmp_path / "c.db")
    machine = _approval_machine(store)
    machine.invoke({}, thread_id="t5")
    assert store.load("t5") is not None

    token = CancelToken()
    token.cancel()
    with pytest.raises(RunCancelled):
        machine.invoke(Resume("approve"), thread_id="t5", cancel=token)
    assert store.load("t5") is None


def test_cancel_token_asks_the_host_check() -> None:
    requested = {"stop": False}
    token = CancelToken(lambda: requested["stop"])
    assert token.cancelled is False
    requested["stop"] = True
    assert token.cancelled is True
    requested["stop"] = False
    assert token.cancelled is True  # once stopped, stays stopped


def test_the_waiting_question_is_kept_with_the_checkpoint(tmp_path) -> None:
    store = SqliteCheckpointStore(tmp_path / "c.db")
    machine = _approval_machine(store)
    machine.invoke({}, thread_id="t6")
    assert store.load("t6")[1][PENDING_KEY] == {"proposal": "diff"}
    done = machine.invoke(Resume("approve"), thread_id="t6")
    assert PENDING_KEY not in done
