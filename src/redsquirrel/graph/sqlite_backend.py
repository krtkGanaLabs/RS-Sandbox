"""SQLite graph backend. The default.

Nodes are the existing ``files`` and ``symbols`` tables; only ``graph_edges`` is
new. Variable-depth traversals - inheritance chains and include closures - are
``WITH RECURSIVE``, which SQLite has supported for years and which is more than
adequate for the shallow, depth-bounded walks V1 performs.

Why this rather than a graph database:

* Nothing to install, so nothing to get approved.
* One store instead of two, which removes the consistency problem the original
  graph-database design had to be careful about.
* No network hop. These queries run in-process and are typically faster than
  the equivalent Bolt round trip.

Where it would stop being the right answer: genuine graph algorithms over the
whole codebase - PageRank, community detection, unbounded shortest path. V1 has
none of those. If it grows them, a dedicated graph database becomes worth
its install and audit cost again - and `graph/base.py` is the seam to add it.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from redsquirrel.graph.base import (
    MAX_CALL_DEPTH,
    MAX_INCLUDE_DEPTH,
    MAX_INHERIT_DEPTH,
    QUERY_NAMES,
    WriteCounts,
)
from redsquirrel.logging import get_logger
from redsquirrel.storage.engine import Database

log = get_logger(__name__)

CONTAINS, CALLS, INHERITS, INCLUDES = "CONTAINS", "CALLS", "INHERITS", "INCLUDES"

_UPSERT = """
INSERT INTO graph_edges(repo_id, type, src_id, dst_id, line, confidence, resolution, access)
VALUES (:repo_id, :type, :src_id, :dst_id, :line, :confidence, :resolution, :access)
ON CONFLICT(type, src_id, dst_id, line) DO UPDATE SET
    confidence = excluded.confidence,
    resolution = excluded.resolution,
    access     = excluded.access
"""


class SqliteGraphWriter:
    """Writes edges only - the nodes are already in ``files`` and ``symbols``."""

    def __init__(self, db: Database) -> None:
        self.db = db

    def _insert(self, rows: list[dict[str, Any]]) -> int:
        if not rows:
            return 0
        with self.db.transaction() as conn:
            conn.executemany(_UPSERT, rows)
        return len(rows)

    @staticmethod
    def _edge(repo_id: str, type_: str, src: str, dst: str, line: int = 0,
              confidence: float = 1.0, resolution: str | None = None,
              access: str | None = None) -> dict[str, Any]:
        return {"repo_id": repo_id, "type": type_, "src_id": src, "dst_id": dst,
                "line": line, "confidence": confidence, "resolution": resolution,
                "access": access}

    def write_nodes(self, files, classes, functions, method_links) -> WriteCounts:  # type: ignore[no-untyped-def]
        """Emit CONTAINS edges. The node rows themselves were already persisted
        by the indexing pipeline, so this backend never duplicates them."""
        rows: list[dict[str, Any]] = []
        for sym in (*classes, *functions):
            rows.append(self._edge(sym["repo_id"], CONTAINS, sym["file_key"], sym["key"]))
        for link in method_links:
            repo = link.get("repo_id")
            if repo is None:
                continue
            rows.append(self._edge(repo, CONTAINS, link["class_key"], link["function_key"]))
        written = self._insert(rows)
        return WriteCounts(nodes=len(classes) + len(functions) + len(files), edges=written)

    def write_edges(self, calls, inherits, includes) -> WriteCounts:  # type: ignore[no-untyped-def]
        rows: list[dict[str, Any]] = []
        for c in calls:
            rows.append(self._edge(c["repo_id"], CALLS, c["caller_key"], c["callee_key"],
                                   line=c.get("line", 0), confidence=c.get("confidence", 1.0),
                                   resolution=c.get("resolution")))
        for i in inherits:
            rows.append(self._edge(i["repo_id"], INHERITS, i["derived_key"], i["base_key"],
                                   confidence=i.get("confidence", 1.0), access=i.get("access")))
        for inc in includes:
            rows.append(self._edge(inc["repo_id"], INCLUDES, inc["src_key"], inc["dst_key"],
                                   line=inc.get("line", 0)))
        return WriteCounts(edges=self._insert(rows))

    def drop_file(self, file_key: str) -> None:
        """Remove a file's own edges and those of the symbols it contains, so a
        re-parsed file does not leave stale relationships behind."""
        with self.db.transaction() as conn:
            conn.execute(
                """DELETE FROM graph_edges
                   WHERE src_id = :k OR dst_id = :k
                      OR src_id IN (SELECT id FROM symbols WHERE file_id = :k)
                      OR dst_id IN (SELECT id FROM symbols WHERE file_id = :k)""",
                {"k": file_key},
            )

    def drop_repository(self, repo_id: str) -> None:
        with self.db.transaction() as conn:
            conn.execute("DELETE FROM graph_edges WHERE repo_id = ?", (repo_id,))


# ---------------------------------------------------------------------------
# Reads. One named, parameterised statement per entry in QUERY_NAMES.
# ---------------------------------------------------------------------------

_CALLERS_OF = """
SELECT caller.qualified_name AS caller, f.rel_path AS rel_path,
       e.line AS line, e.confidence AS confidence, e.resolution AS resolution
FROM graph_edges e
JOIN symbols callee ON callee.id = e.dst_id
JOIN symbols caller ON caller.id = e.src_id
JOIN files   f      ON f.id      = caller.file_id
WHERE e.type = 'CALLS' AND e.repo_id = :repo_id
  AND callee.qualified_name = :qualified_name
  AND e.confidence >= :min_confidence
ORDER BY e.confidence DESC, caller.qualified_name
LIMIT :limit
"""

# Transitive call walks. Both directions share one shape: seed on the target
# symbol, follow CALLS, and stop at MAX_CALL_DEPTH. `min_confidence` is applied
# at every hop, so a low-confidence edge cannot smuggle a whole subtree into an
# answer. The distance column is what lets the caller render a tree rather than
# a flat list.
_CALL_HIERARCHY_IN = f"""
WITH RECURSIVE walk(id, distance) AS (
    SELECT s.id, 0 FROM symbols s
    WHERE s.repo_id = :repo_id AND s.qualified_name = :qualified_name
  UNION
    SELECT e.src_id, walk.distance + 1
    FROM graph_edges e JOIN walk ON e.dst_id = walk.id
    WHERE e.type = 'CALLS' AND e.repo_id = :repo_id
      AND e.confidence >= :min_confidence
      AND walk.distance < {MAX_CALL_DEPTH}
)
-- A recursive call graph has cycles, so the same symbol is reachable at
-- several depths. Report it once, at the shortest, or a mutually recursive
-- pair fills the output with itself.
SELECT s.qualified_name AS qualified_name, f.rel_path AS rel_path,
       s.start_line AS start_line, MIN(walk.distance) AS distance
FROM walk JOIN symbols s ON s.id = walk.id
JOIN files f ON f.id = s.file_id
WHERE walk.distance > 0
GROUP BY s.id
ORDER BY distance, s.qualified_name
LIMIT :limit
"""

_CALL_HIERARCHY_OUT = f"""
WITH RECURSIVE walk(id, distance) AS (
    SELECT s.id, 0 FROM symbols s
    WHERE s.repo_id = :repo_id AND s.qualified_name = :qualified_name
  UNION
    SELECT e.dst_id, walk.distance + 1
    FROM graph_edges e JOIN walk ON e.src_id = walk.id
    WHERE e.type = 'CALLS' AND e.repo_id = :repo_id
      AND e.confidence >= :min_confidence
      AND walk.distance < {MAX_CALL_DEPTH}
)
-- A recursive call graph has cycles, so the same symbol is reachable at
-- several depths. Report it once, at the shortest, or a mutually recursive
-- pair fills the output with itself.
SELECT s.qualified_name AS qualified_name, f.rel_path AS rel_path,
       s.start_line AS start_line, MIN(walk.distance) AS distance
FROM walk JOIN symbols s ON s.id = walk.id
JOIN files f ON f.id = s.file_id
WHERE walk.distance > 0
GROUP BY s.id
ORDER BY distance, s.qualified_name
LIMIT :limit
"""

_CALLEES_OF = """
SELECT callee.qualified_name AS callee, f.rel_path AS rel_path,
       callee.start_line AS start_line, e.line AS line, e.confidence AS confidence
FROM graph_edges e
JOIN symbols caller ON caller.id = e.src_id
JOIN symbols callee ON callee.id = e.dst_id
JOIN files   f      ON f.id      = callee.file_id
WHERE e.type = 'CALLS' AND e.repo_id = :repo_id
  AND caller.qualified_name = :qualified_name
  AND e.confidence >= :min_confidence
ORDER BY e.confidence DESC, callee.qualified_name
LIMIT :limit
"""

# Transitive closure upward through INHERITS. The depth guard is an explicit
# predicate on the recursive term - without it this walks until it runs out of
# graph, and a cycle would not terminate at all.
_CLASS_ANCESTORS = f"""
WITH RECURSIVE walk(id, distance) AS (
    SELECT s.id, 0 FROM symbols s
    WHERE s.repo_id = :repo_id AND s.qualified_name = :qualified_name
  UNION
    SELECT e.dst_id, walk.distance + 1
    FROM graph_edges e JOIN walk ON e.src_id = walk.id
    WHERE e.type = 'INHERITS' AND walk.distance < {MAX_INHERIT_DEPTH}
)
SELECT s.qualified_name AS base, f.rel_path AS rel_path, walk.distance AS distance
FROM walk
JOIN symbols s ON s.id = walk.id
JOIN files   f ON f.id = s.file_id
WHERE walk.distance > 0
ORDER BY walk.distance
LIMIT :limit
"""

_CLASS_DESCENDANTS = f"""
WITH RECURSIVE walk(id, distance) AS (
    SELECT s.id, 0 FROM symbols s
    WHERE s.repo_id = :repo_id AND s.qualified_name = :qualified_name
  UNION
    SELECT e.src_id, walk.distance + 1
    FROM graph_edges e JOIN walk ON e.dst_id = walk.id
    WHERE e.type = 'INHERITS' AND walk.distance < {MAX_INHERIT_DEPTH}
)
SELECT s.qualified_name AS derived, f.rel_path AS rel_path, walk.distance AS distance
FROM walk
JOIN symbols s ON s.id = walk.id
JOIN files   f ON f.id = s.file_id
WHERE walk.distance > 0
ORDER BY walk.distance
LIMIT :limit
"""

_CLASS_METHODS = """
SELECT m.qualified_name AS method, m.signature AS signature,
       f.rel_path AS rel_path, m.start_line AS start_line
FROM graph_edges e
JOIN symbols c ON c.id = e.src_id
JOIN symbols m ON m.id = e.dst_id
JOIN files   f ON f.id = m.file_id
WHERE e.type = 'CONTAINS' AND e.repo_id = :repo_id
  AND c.qualified_name = :qualified_name
  AND m.kind IN ('function', 'method')
ORDER BY m.start_line
LIMIT :limit
"""

# Needs no edges at all - containment is implied by symbols.file_id.
_FILE_SYMBOLS = """
SELECT s.kind AS kind, s.qualified_name AS qualified_name,
       s.start_line AS start_line, s.end_line AS end_line
FROM symbols s
JOIN files f ON f.id = s.file_id
WHERE f.repo_id = :repo_id AND lower(f.rel_path) = lower(:rel_path)
ORDER BY s.start_line
LIMIT :limit
"""

_INCLUDED_BY = """
SELECT src.rel_path AS rel_path, e.line AS line
FROM graph_edges e
JOIN files src ON src.id = e.src_id
JOIN files dst ON dst.id = e.dst_id
WHERE e.type = 'INCLUDES' AND e.repo_id = :repo_id
  AND lower(dst.rel_path) = lower(:rel_path)
ORDER BY src.rel_path
LIMIT :limit
"""

_INCLUDES_OF = """
SELECT dst.rel_path AS rel_path, 0 AS is_system, e.line AS line
FROM graph_edges e
JOIN files src ON src.id = e.src_id
JOIN files dst ON dst.id = e.dst_id
WHERE e.type = 'INCLUDES' AND e.repo_id = :repo_id
  AND lower(src.rel_path) = lower(:rel_path)
ORDER BY dst.rel_path
LIMIT :limit
"""

# Both directions in one pass, so the caller gets an undirected view with the
# direction preserved as a flag, so callers get an undirected view without
# losing which way each edge points.
_NEIGHBOURHOOD = """
WITH me AS (
    SELECT id FROM symbols WHERE repo_id = :repo_id AND qualified_name = :qualified_name
)
SELECT other.qualified_name AS other, e.type AS relation, 1 AS outgoing,
       f.rel_path AS rel_path, e.confidence AS confidence, e.line AS line
FROM graph_edges e
JOIN me ON e.src_id = me.id
JOIN symbols other ON other.id = e.dst_id
JOIN files   f     ON f.id     = other.file_id
WHERE e.type IN ('CALLS', 'INHERITS', 'CONTAINS') AND e.confidence >= :min_confidence
UNION ALL
SELECT other.qualified_name, e.type, 0,
       f.rel_path, e.confidence, e.line
FROM graph_edges e
JOIN me ON e.dst_id = me.id
JOIN symbols other ON other.id = e.src_id
JOIN files   f     ON f.id     = other.file_id
WHERE e.type IN ('CALLS', 'INHERITS', 'CONTAINS') AND e.confidence >= :min_confidence
LIMIT :limit
"""

_IMPACT_DEPENDENTS = f"""
WITH RECURSIVE walk(id, distance) AS (
    SELECT f.id, 0 FROM files f
    WHERE f.repo_id = :repo_id AND lower(f.rel_path) = lower(:rel_path)
  UNION
    SELECT e.src_id, walk.distance + 1
    FROM graph_edges e JOIN walk ON e.dst_id = walk.id
    WHERE e.type = 'INCLUDES' AND walk.distance < {MAX_INCLUDE_DEPTH}
)
SELECT DISTINCT f.rel_path AS rel_path
FROM walk JOIN files f ON f.id = walk.id
WHERE walk.distance > 0
ORDER BY f.rel_path
LIMIT :limit
"""

_IMPACT_CALLERS = """
SELECT DISTINCT caller.qualified_name AS qualified_name
FROM graph_edges e
JOIN symbols callee ON callee.id = e.dst_id
JOIN symbols caller ON caller.id = e.src_id
JOIN files   cf     ON cf.id     = callee.file_id
WHERE e.type = 'CALLS' AND e.repo_id = :repo_id
  AND lower(cf.rel_path) = lower(:rel_path)
  AND caller.file_id <> callee.file_id
  AND e.confidence >= :min_confidence
ORDER BY caller.qualified_name
LIMIT :limit
"""

_REPO_STATS = """
SELECT 'File' AS label, COUNT(*) AS count FROM files WHERE repo_id = :repo_id
UNION ALL
SELECT 'Class', COUNT(*) FROM symbols
  WHERE repo_id = :repo_id AND kind IN ('class', 'struct')
UNION ALL
SELECT 'Function', COUNT(*) FROM symbols
  WHERE repo_id = :repo_id AND kind IN ('function', 'method')
UNION ALL
SELECT type, COUNT(*) FROM graph_edges WHERE repo_id = :repo_id GROUP BY type
"""

REGISTRY: dict[str, str] = {
    "callers_of": _CALLERS_OF,
    "callees_of": _CALLEES_OF,
    "call_hierarchy_in": _CALL_HIERARCHY_IN,
    "call_hierarchy_out": _CALL_HIERARCHY_OUT,
    "class_ancestors": _CLASS_ANCESTORS,
    "class_descendants": _CLASS_DESCENDANTS,
    "class_methods": _CLASS_METHODS,
    "file_symbols": _FILE_SYMBOLS,
    "included_by": _INCLUDED_BY,
    "includes_of": _INCLUDES_OF,
    "neighbourhood": _NEIGHBOURHOOD,
    "repo_stats": _REPO_STATS,
    # impact_of_file is composed from two statements; handled in run().
}

_ACCEPTED_PARAMS = ("repo_id", "qualified_name", "rel_path", "min_confidence", "limit")


class SqliteGraphQueries:
    """The complete graph read surface. One statement per name in QUERY_NAMES."""

    def __init__(self, db: Database, min_confidence: float = 0.4) -> None:
        self.db = db
        self.min_confidence = min_confidence

    def run(self, name: str, **params: Any) -> list[dict[str, Any]]:
        if name not in QUERY_NAMES:
            raise KeyError(f"unknown graph query {name!r}")
        params.setdefault("min_confidence", self.min_confidence)
        params.setdefault("limit", 50)
        params.pop("depth", None)  # depth is fixed in the recursive terms

        if name == "impact_of_file":
            return [self._impact(params)]

        bound = {k: params.get(k) for k in _ACCEPTED_PARAMS}
        rows = self.db.connection.execute(REGISTRY[name], bound).fetchall()
        return [dict(r) for r in rows]

    def _impact(self, params: dict[str, Any]) -> dict[str, Any]:
        bound = {k: params.get(k) for k in _ACCEPTED_PARAMS}
        dependents = self.db.connection.execute(_IMPACT_DEPENDENTS, bound).fetchall()
        callers = self.db.connection.execute(_IMPACT_CALLERS, bound).fetchall()
        return {
            "dependent_files": [r["rel_path"] for r in dependents],
            "external_callers": [r["qualified_name"] for r in callers],
        }

    # -- convenience wrappers over run() -----------------------------------
    def callers_of(self, repo_id: str, qualified_name: str, limit: int = 25) -> list[dict[str, Any]]:
        return self.run("callers_of", repo_id=repo_id, qualified_name=qualified_name, limit=limit)

    def callees_of(self, repo_id: str, qualified_name: str, limit: int = 25) -> list[dict[str, Any]]:
        return self.run("callees_of", repo_id=repo_id, qualified_name=qualified_name, limit=limit)

    def neighbourhood(self, repo_id: str, qualified_name: str, limit: int = 30) -> list[dict[str, Any]]:
        return self.run("neighbourhood", repo_id=repo_id, qualified_name=qualified_name, limit=limit)

    def stats(self, repo_id: str) -> dict[str, int]:
        return {r["label"]: r["count"] for r in self.run("repo_stats", repo_id=repo_id)}


class SqliteGraphClient:
    """Keeps the container and health check uniform even though there is
    nothing to connect to.

    There is nothing to connect to, so verification always succeeds and schema
    setup is a no-op - the tables arrive with the normal SQLite migration.
    """

    backend = "sqlite"

    def __init__(self, db: Database) -> None:
        self.db = db

    def verify(self) -> bool:
        self.db.connection.execute("SELECT 1 FROM graph_edges LIMIT 1")
        return True

    def ensure_schema(self) -> None:
        return None

    def close(self) -> None:
        return None
