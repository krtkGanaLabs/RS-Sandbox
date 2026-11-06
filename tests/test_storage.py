from __future__ import annotations

from datetime import UTC, datetime

from redsquirrel.domain.ids import file_id, repo_id
from redsquirrel.domain.models import Language, ParseStatus, Role, SourceFile, Symbol, SymbolKind
from redsquirrel.storage.repositories.chat_repo import ChatDao
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao


def _repo(db):
    return RepositoryDao(db).upsert("engine", "C:/work/engine")


def test_migration_creates_schema(db) -> None:
    tables = {
        r["name"]
        for r in db.connection.execute("SELECT name FROM sqlite_master WHERE type='table'")
    }
    for expected in ("repositories", "files", "symbols", "conversations", "messages",
                     "change_proposals", "traces", "index_runs"):
        assert expected in tables


def test_incremental_detection_by_hash(db) -> None:
    repo = _repo(db)
    files = FileDao(db)
    sf = SourceFile(
        id=file_id(repo.id, "a.cpp"), repo_id=repo.id, rel_path="a.cpp",
        language=Language.CPP, size_bytes=10, sha256="aaa", mtime_ns=1,
    )
    files.bulk_upsert([sf])
    assert files.stale_or_new(repo.id, {sf.id: "aaa"}) == set()
    assert files.stale_or_new(repo.id, {sf.id: "bbb"}) == {sf.id}


def test_symbol_fts_search(db) -> None:
    repo = _repo(db)
    files, symbols = FileDao(db), SymbolDao(db)
    fid = file_id(repo.id, "session.cpp")
    files.bulk_upsert([SourceFile(id=fid, repo_id=repo.id, rel_path="session.cpp",
                                  language=Language.CPP, size_bytes=1, sha256="x", mtime_ns=1)])
    symbols.replace_for_file(fid, [
        Symbol(id="s1", repo_id=repo.id, file_id=fid, kind=SymbolKind.METHOD,
               name="reconnect", qualified_name="net::SessionManager::reconnect",
               start_line=5, end_line=9, signature="void reconnect()"),
    ])
    hits = symbols.search(repo.id, '"reconn"*')
    assert hits and hits[0][0].name == "reconnect"


def test_symbols_are_replaced_not_duplicated(db) -> None:
    repo = _repo(db)
    files, symbols = FileDao(db), SymbolDao(db)
    fid = file_id(repo.id, "a.cpp")
    files.bulk_upsert([SourceFile(id=fid, repo_id=repo.id, rel_path="a.cpp",
                                  language=Language.CPP, size_bytes=1, sha256="x", mtime_ns=1)])
    row = Symbol(id="s1", repo_id=repo.id, file_id=fid, kind=SymbolKind.FUNCTION,
                 name="f", qualified_name="f", start_line=1, end_line=2)
    symbols.replace_for_file(fid, [row])
    symbols.replace_for_file(fid, [row])
    assert symbols.count(repo.id) == 1


def test_chat_round_trip(db) -> None:
    repo = _repo(db)
    chat = ChatDao(db)
    conv = chat.create_conversation(repo.id, "first")
    chat.add_message(conv.id, Role.USER, "where is reconnect")
    chat.add_message(conv.id, Role.ASSISTANT, "in session.cpp")
    assert [m.role.value for m in chat.messages(conv.id)] == ["user", "assistant"]
    assert len(chat.recent_turns(conv.id, 1)) == 1
