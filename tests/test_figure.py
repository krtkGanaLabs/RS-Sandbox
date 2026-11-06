"""Plan figures come from the graph only: focus nodes, real call edges, bounded size."""

from __future__ import annotations

from redsquirrel.agent.figure import build_figure


class FakeGraph:
    def callers_of(self, repo_id, name, limit):
        return [{"caller": "app::main", "rel_path": "main.cpp"}] if name == "core::Retry::run" else []

    def callees_of(self, repo_id, name, limit):
        if name == "core::Retry::run":
            return [{"callee": "core::Clock::now", "rel_path": "clock.cpp"}]
        raise KeyError(name)   # unknown symbol: no edges, no crash


def test_figure_has_focus_and_context_nodes_with_real_edges() -> None:
    figure = build_figure(FakeGraph(), "r", [{"name": "core::Retry::run", "rel_path": "retry.cpp"},
                                             {"name": "core::Missing"}])
    kinds = {n["id"]: n["kind"] for n in figure["nodes"]}
    assert kinds == {"core::Retry::run": "focus", "core::Missing": "focus",
                     "app::main": "context", "core::Clock::now": "context"}
    assert {(e["from"], e["to"]) for e in figure["edges"]} == {
        ("app::main", "core::Retry::run"), ("core::Retry::run", "core::Clock::now")}
    assert next(n for n in figure["nodes"] if n["id"] == "core::Retry::run")["label"] == "Retry::run"
