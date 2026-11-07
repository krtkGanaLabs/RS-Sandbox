"""Starting context, the conversation's working set, and grep."""

from __future__ import annotations

from types import SimpleNamespace

from redsquirrel.agent.context_seed import build_seed
from redsquirrel.agent.loop_workflow import _messages
from redsquirrel.config import RetrievalSettings
from redsquirrel.graph.atlas import save_atlas
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao
from redsquirrel.agent.tools.search_tools import grep_files
from redsquirrel.storage.repositories.working_set_repo import WorkingSetDao


def test_working_set_keeps_order_edits_and_removals(db) -> None:
    files = WorkingSetDao(db)
    files.add("c1", ["a.cpp", "b.cpp"], "read")
    files.add("c1", ["b.cpp"], "edited")
    files.add("c1", ["b.cpp"], "read")                     # a later read keeps "edited"
    files.add("c2", ["other.cpp"], "read")
    assert {e["rel_path"]: e["source"] for e in files.list("c1")} == {"a.cpp": "read", "b.cpp": "edited"}
    files.exclude("c1", "a.cpp")
    files.add("c1", ["a.cpp"], "read")                     # removed by the person: stays out
    assert [e["rel_path"] for e in files.list("c1")] == ["b.cpp"]


def test_seed_has_the_overview_and_the_files_already_used(db, tmp_path) -> None:
    repo = RepositoryDao(db).upsert("demo", str(tmp_path))
    save_atlas(db, repo.id, {"modules": [{"name": "Motion", "files": 4, "symbols": 30},
                                         {"name": "Io", "files": 1, "symbols": 2}],
                             "entry_points": [{"name": "main", "rel_path": "src/main.cpp"}]})
    tokenize = lambda text: text.split()
    deps = SimpleNamespace(
        settings=SimpleNamespace(retrieval=RetrievalSettings()),
        search=SimpleNamespace(symbols_matching=lambda *_args, **_kw: []),
        files=FileDao(db), symbols=SymbolDao(db),
        context_builder=SimpleNamespace(tokenize=tokenize))
    seed = build_seed(deps, repo.id, str(tmp_path), "Where is homing?", [], ["src/Axis.cpp"])
    assert seed["text"].startswith("## Starting context")
    assert "Motion (4 files), Io (1 files)" in seed["text"] and "main (src/main.cpp)" in seed["text"]
    assert "already used: src/Axis.cpp" in seed["text"]
    assert seed["files"] == [] and seed["tokens"] > 0


def test_seed_goes_into_the_first_message_instead_of_pin_names() -> None:
    state = {"question": "Where is the axis homed?", "pinned_paths": ["Axis.cpp"],
             "seed_text": "## Starting context\nAxis::Home in Axis.cpp:40"}
    question = _messages(state)[-1].content
    assert "## Starting context" in question and "Pinned files:" not in question
    assert "Pinned files: Axis.cpp" in _messages({"question": "q", "pinned_paths": ["Axis.cpp"]})[-1].content


def _grep_context(tmp_path):
    (tmp_path / "src").mkdir()
    (tmp_path / "src" / "Axis.cpp").write_text("void Home()\n{\n    MoveTo(0); // home\n}\n", encoding="utf-8")
    (tmp_path / "src" / "Io.cpp").write_text("int x = 0;\n", encoding="utf-8")
    (tmp_path / "secret.txt").write_text("home\n", encoding="utf-8")
    files = SimpleNamespace(list=lambda _rid, limit=0: [SimpleNamespace(rel_path="src/Axis.cpp"),
                                                       SimpleNamespace(rel_path="src/Io.cpp")])
    return SimpleNamespace(repo_id="r", root=tmp_path, files=files, recorder=None)


def test_grep_returns_snippets_with_context(tmp_path) -> None:
    result = grep_files(_grep_context(tmp_path), "moveto\\(", context_lines=1)
    assert result["files_searched"] == 2
    assert [(m["rel_path"], m["line"]) for m in result["matches"]] == [("src/Axis.cpp", 3)]
    assert result["matches"][0]["snippet"] == "      2 | {\n>     3 |     MoveTo(0); // home\n      4 | }"


def test_grep_stays_inside_the_repository_and_takes_bad_patterns_literally(tmp_path) -> None:
    ctx = _grep_context(tmp_path / "repo") if (tmp_path / "repo").mkdir() is None else None
    (tmp_path / "outside.txt").write_text("MoveTo(\n", encoding="utf-8")
    assert grep_files(ctx, "MoveTo(", paths=["../outside.txt"])["matches"] == []
    assert len(grep_files(ctx, "MoveTo(", paths=["src/Axis.cpp"])["matches"]) == 1   # "(" alone is not a valid regex

