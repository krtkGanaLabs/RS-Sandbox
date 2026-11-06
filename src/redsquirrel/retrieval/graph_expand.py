"""Expand a set of seed symbols into graph facts and neighbour symbols.

Two outputs, because they serve different purposes in the prompt:

* ``GraphFact`` lines - cheap relationship statements the model can reason over
  without seeing code ("A::run CALLS B::step").
* neighbour symbol names - candidates for the slicer to turn into actual code,
  when the question needs the body and not just the edge.
"""

from __future__ import annotations

from dataclasses import dataclass, field

from redsquirrel.domain.ids import RepoId
from redsquirrel.domain.retrieval import GraphFact
from redsquirrel.graph.sqlite_backend import SqliteGraphQueries
from redsquirrel.logging import get_logger

log = get_logger(__name__)


@dataclass(slots=True)
class Expansion:
    facts: list[GraphFact] = field(default_factory=list)
    neighbour_qnames: list[str] = field(default_factory=list)


class GraphExpander:
    def __init__(self, queries: SqliteGraphQueries, max_facts: int = 40) -> None:
        self.queries = queries
        self.max_facts = max_facts

    def hierarchy(
        self, repo_id: RepoId, qualified_name: str, incoming: bool = True,
        limit: int = 12,
    ) -> list[dict]:
        """Transitive callers or callees, as the named query already computes.

        `around_symbols` returns the immediate neighbourhood, which answers "who
        calls this" one level deep. "What breaks if I change this" is a
        different question and the recursive query already exists - it was
        simply not reachable from anything the model could use.
        """
        name = "call_hierarchy_in" if incoming else "call_hierarchy_out"
        try:
            return self.queries.run(
                name, repo_id=repo_id, qualified_name=qualified_name, limit=limit)
        except Exception as exc:                     # graph unavailable, or no such symbol
            log.debug("call hierarchy unavailable for %s: %s", qualified_name, exc)
            return []

    def around_symbols(
        self, repo_id: RepoId, qualified_names: list[str], per_symbol: int = 12
    ) -> Expansion:
        out = Expansion()
        seen: set[tuple[str, str, str]] = set()
        for qname in qualified_names:
            if len(out.facts) >= self.max_facts:
                break
            for row in self.queries.neighbourhood(repo_id, qname, limit=per_symbol):
                other = row.get("other")
                if not other:
                    continue
                relation = row["relation"]
                subject, obj = (qname, other) if row.get("outgoing") else (other, qname)
                key = (subject, relation, obj)
                if key in seen:
                    continue
                seen.add(key)
                out.facts.append(
                    GraphFact(
                        subject=subject, relation=relation, obj=obj,
                        confidence=float(row.get("confidence") or 1.0),
                        rel_path=row.get("rel_path"), line=row.get("line"),
                    )
                )
                out.neighbour_qnames.append(other)
                if len(out.facts) >= self.max_facts:
                    break
        return out

    def impact_of_file(self, repo_id: RepoId, rel_path: str) -> Expansion:
        """What a change to this file could affect: files that include it and
        functions that call into it. This is the query behind 'what breaks if
        I change this'."""
        out = Expansion()
        rows = self.queries.run("impact_of_file", repo_id=repo_id, rel_path=rel_path)
        if not rows:
            return out
        row = rows[0]
        for dependent in (row.get("dependent_files") or [])[:20]:
            if dependent:
                out.facts.append(GraphFact(subject=dependent, relation="INCLUDES", obj=rel_path))
        for caller in (row.get("external_callers") or [])[:20]:
            if caller:
                out.facts.append(GraphFact(subject=caller, relation="CALLS INTO", obj=rel_path))
                out.neighbour_qnames.append(caller)
        return out
