"""Diagram data for a plan, built from the code graph - no model involved.

The model only names the functions that matter; every node and edge here comes
from the index, so a figure cannot show a relationship that is not in the code.
The UI draws it on an ImGui canvas (node-editor style); this module only says
what to draw:

    {"nodes": [{"id", "label", "rel_path", "kind": "focus" | "context"}],
     "edges": [{"from", "to", "kind": "calls"}]}
"""

from __future__ import annotations

from typing import Any

MAX_FOCUS = 6
MAX_NEIGHBOURS = 4


def _label(qualified_name: str) -> str:
    parts = qualified_name.split("::")
    return "::".join(parts[-2:]) if len(parts) > 1 else qualified_name


def build_figure(graph: Any, repo_id: str, functions: list[dict[str, Any]]) -> dict[str, Any]:
    nodes: dict[str, dict[str, Any]] = {}
    edges: set[tuple[str, str]] = set()

    def add(name: str, kind: str, rel_path: str = "") -> None:
        if name not in nodes:
            nodes[name] = {"id": name, "label": _label(name), "rel_path": rel_path, "kind": kind}
        elif kind == "focus":
            nodes[name]["kind"] = "focus"

    focus = [f for f in functions if isinstance(f, dict) and f.get("name")][:MAX_FOCUS]
    for function in focus:
        add(function["name"], "focus", function.get("rel_path", ""))
    for function in focus:
        name = function["name"]
        try:
            callers = graph.callers_of(repo_id, name, MAX_NEIGHBOURS)
            callees = graph.callees_of(repo_id, name, MAX_NEIGHBOURS)
        except Exception:  # noqa: BLE001 - a missing symbol just has no edges
            continue
        for row in callers:
            if row.get("caller"):
                add(row["caller"], "context", row.get("rel_path", ""))
                edges.add((row["caller"], name))
        for row in callees:
            if row.get("callee"):
                add(row["callee"], "context", row.get("rel_path", ""))
                edges.add((name, row["callee"]))
    return {"nodes": list(nodes.values()),
            "edges": [{"from": a, "to": b, "kind": "calls"} for a, b in sorted(edges)]}
