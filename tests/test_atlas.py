"""The atlas is derived from the index alone: modules, hotspots, hierarchies, entry points."""

from __future__ import annotations

from redsquirrel.graph.atlas import build_atlas, load_atlas, save_atlas
from redsquirrel.storage.repositories._common import now, to_db


def _seed(db) -> None:
    with db.transaction() as conn:
        conn.execute("INSERT INTO repositories(id, name, root_path, parser_backend, created_at) "
                     "VALUES ('r', 'repo', '/x', 'treesitter', ?)", (to_db(now()),))
        files = [("f1", "src/core/retry.cpp"), ("f2", "src/core/retry.h"), ("f3", "app/main.cpp")]
        conn.executemany("INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, "
                         "mtime_ns) VALUES (?, 'r', ?, 'cpp', 1, 'h', 0)", files)
        symbols = [("run", "f1", "function", "core::Retry::run"), ("now", "f1", "function", "core::now"),
                   ("base", "f2", "class", "core::Policy"), ("derived", "f2", "class", "core::Fixed"),
                   ("main", "f3", "function", "main")]
        conn.executemany("INSERT INTO symbols(id, repo_id, file_id, kind, name, qualified_name, "
                         "start_line, end_line) VALUES (?, 'r', ?, ?, ?, ?, 1, 2)",
                         [(i, f, k, q.split('::')[-1], q) for i, f, k, q in symbols])
        edges = [("CALLS", "main", "run"), ("CALLS", "run", "now"), ("CALLS", "main", "now"),
                 ("INHERITS", "derived", "base"), ("INCLUDES", "f3", "f2")]
        conn.executemany("INSERT INTO graph_edges(repo_id, type, src_id, dst_id) VALUES ('r', ?, ?, ?)",
                         edges)


def test_atlas_summarises_the_index(db) -> None:
    _seed(db)
    atlas = build_atlas(db, "r")
    modules = {m["name"]: m for m in atlas["modules"]}
    assert modules["src/core"]["files"] == 2 and modules["src/core"]["classes"] == 2
    assert modules["app"]["includes"] == {"src/core": 1}
    assert atlas["most_called"][0] == {"name": "core::now", "rel_path": "src/core/retry.cpp",
                                       "line": 1, "count": 2}
    assert atlas["most_calling"][0]["name"] == "main"
    assert atlas["hierarchies"][0]["name"] == "core::Policy"
    assert [e["name"] for e in atlas["entry_points"]] == ["main"]

    save_atlas(db, "r", atlas)
    save_atlas(db, "r", atlas)                 # rebuilding replaces, never duplicates
    assert load_atlas(db, "r")["most_called"][0]["name"] == "core::now"
