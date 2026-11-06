from __future__ import annotations

import pytest

from redsquirrel.domain.ids import file_id, repo_id
from redsquirrel.domain.models import Language

pytest.importorskip("tree_sitter_cpp")

from redsquirrel.ingest.parsers.treesitter_cpp import TreeSitterCppParser  # noqa: E402
from redsquirrel.ingest.resolver import CONFIDENCE, Resolver  # noqa: E402


@pytest.fixture()
def resolved(sample_repo):
    parser = TreeSitterCppParser()
    rid = repo_id(str(sample_repo))
    paths = ["core/session.h", "core/session.cpp"]
    parsed = {
        p: parser.parse(p, (sample_repo / p).read_bytes(), Language.CPP) for p in paths
    }
    file_ids = {p: file_id(rid, p) for p in paths}
    resolver = Resolver(rid)
    index = resolver.build_index(parsed, file_ids)
    return resolver.resolve(parsed, index)


def test_include_edge_resolves_to_indexed_file(resolved) -> None:
    assert len(resolved.includes) == 1


def test_inherits_edge_is_resolved(resolved) -> None:
    assert resolved.inherits, "SessionManager : public Transport should produce an edge"
    assert resolved.inherits[0]["confidence"] >= 0.8


def test_call_edges_carry_confidence_and_rule(resolved) -> None:
    assert resolved.calls
    for edge in resolved.calls:
        assert 0.0 < edge["confidence"] <= 1.0
        assert edge["resolution"] in CONFIDENCE


def test_nodes_are_emitted_for_graph_write(resolved) -> None:
    assert len(resolved.files) == 2
    assert {c["name"] for c in resolved.classes} >= {"Transport", "SessionManager"}
    assert resolved.functions
