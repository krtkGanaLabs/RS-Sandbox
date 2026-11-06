"""The repository atlas: an overview of a code base built from the index alone.

No model is involved. Rebuilt after each index run, it answers "what is in
here and where are the important parts" so both the UI and the agent can start
from it:

* modules    - top-level folders with their size and which other modules they include
* hotspots   - functions called from the most places, and those calling the most
* hierarchies - base classes with the most derived classes
* entry points - main-like functions
"""

from __future__ import annotations

import json
from typing import Any

from redsquirrel.storage.repositories._common import now, to_db

MODULE_DEPTH = 2
TOP = 12
_ENTRY_NAMES = ("main", "wmain", "WinMain", "wWinMain", "DllMain")


def _module(rel_path: str) -> str:
    parts = rel_path.replace("\\", "/").split("/")[:-1]
    return "/".join(parts[:MODULE_DEPTH]) or "."


def build_atlas(db: Any, repo_id: str, min_confidence: float = 0.4) -> dict[str, Any]:
    conn = db.connection
    modules: dict[str, dict[str, Any]] = {}
    for row in conn.execute(
            "SELECT f.rel_path, COUNT(s.id) AS symbols, "
            "SUM(s.kind IN ('class', 'struct')) AS classes "
            "FROM files f LEFT JOIN symbols s ON s.file_id = f.id "
            "WHERE f.repo_id = ? GROUP BY f.id", (repo_id,)):
        module = modules.setdefault(_module(row["rel_path"]),
                                    {"files": 0, "symbols": 0, "classes": 0, "includes": {}})
        module["files"] += 1
        module["symbols"] += row["symbols"] or 0
        module["classes"] += row["classes"] or 0

    for row in conn.execute(
            "SELECT src.rel_path AS src, dst.rel_path AS dst FROM graph_edges e "
            "JOIN files src ON src.id = e.src_id JOIN files dst ON dst.id = e.dst_id "
            "WHERE e.repo_id = ? AND e.type = 'INCLUDES'", (repo_id,)):
        source, target = _module(row["src"]), _module(row["dst"])
        if source != target and source in modules:
            includes = modules[source]["includes"]
            includes[target] = includes.get(target, 0) + 1

    def ranked(column: str) -> list[dict[str, Any]]:
        other = "dst_id" if column == "src_id" else "src_id"
        return [dict(row) for row in conn.execute(
            f"SELECT s.qualified_name AS name, f.rel_path AS rel_path, s.start_line AS line, "
            f"COUNT(DISTINCT e.{other}) AS count FROM graph_edges e "
            f"JOIN symbols s ON s.id = e.{column} JOIN files f ON f.id = s.file_id "
            f"WHERE e.repo_id = ? AND e.type = 'CALLS' AND e.confidence >= ? "
            f"GROUP BY e.{column} ORDER BY count DESC, name LIMIT ?",
            (repo_id, min_confidence, TOP))]

    hierarchies = [dict(row) for row in conn.execute(
        "SELECT s.qualified_name AS name, f.rel_path AS rel_path, COUNT(*) AS derived "
        "FROM graph_edges e JOIN symbols s ON s.id = e.dst_id JOIN files f ON f.id = s.file_id "
        "WHERE e.repo_id = ? AND e.type = 'INHERITS' "
        "GROUP BY e.dst_id ORDER BY derived DESC, name LIMIT ?", (repo_id, TOP))]

    placeholders = ",".join("?" * len(_ENTRY_NAMES))
    entry_points = [dict(row) for row in conn.execute(
        f"SELECT s.qualified_name AS name, f.rel_path AS rel_path, s.start_line AS line "
        f"FROM symbols s JOIN files f ON f.id = s.file_id "
        f"WHERE s.repo_id = ? AND s.is_definition = 1 AND s.name IN ({placeholders}) "
        f"ORDER BY f.rel_path", (repo_id, *_ENTRY_NAMES))]

    return {
        "modules": [{"name": name, **data} for name, data in sorted(modules.items())],
        "most_called": ranked("dst_id"),
        "most_calling": ranked("src_id"),
        "hierarchies": hierarchies,
        "entry_points": entry_points,
    }


def save_atlas(db: Any, repo_id: str, atlas: dict[str, Any]) -> None:
    with db.transaction() as conn:
        conn.execute("INSERT INTO atlas(repo_id, data, built_at) VALUES (?, ?, ?) "
                     "ON CONFLICT(repo_id) DO UPDATE SET data = excluded.data, "
                     "built_at = excluded.built_at",
                     (repo_id, json.dumps(atlas), to_db(now())))


def load_atlas(db: Any, repo_id: str) -> dict[str, Any] | None:
    row = db.connection.execute("SELECT data, built_at FROM atlas WHERE repo_id = ?",
                                (repo_id,)).fetchone()
    return {**json.loads(row["data"]), "built_at": row["built_at"]} if row else None
