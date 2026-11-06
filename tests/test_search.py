from __future__ import annotations

from redsquirrel.domain.ids import FileId, RepoId, SymbolId
from redsquirrel.domain.models import Symbol, SymbolKind
from redsquirrel.retrieval.search import CodeSearch, to_fts_query


def _symbol(symbol_id: str, name: str, qualified_name: str) -> Symbol:
    return Symbol(
        id=SymbolId(symbol_id),
        repo_id=RepoId("repo"),
        file_id=FileId("file"),
        kind=SymbolKind.FUNCTION,
        name=name,
        qualified_name=qualified_name,
        start_line=1,
        end_line=2,
    )


class _Symbols:
    def __init__(self, hits: list[tuple[Symbol, float]]) -> None:
        self.hits = hits
        self.queries: list[str] = []

    def search(self, _repo_id, query: str, _limit: int):
        self.queries.append(query)
        return self.hits


def test_symbol_search_ranks_qualified_match_above_generic_prefixes() -> None:
    generic = _symbol("generic", "begin", "begin")
    macro_match = _symbol("macro", "BeginGroup", "BeginGroup")
    target = _symbol("target", "Begin", "ImGui::Begin")
    symbols = _Symbols([(generic, 10.0), (macro_match, 20.0), (target, 1.0)])
    search = CodeSearch(symbols, object())  # type: ignore[arg-type]

    hits = search.symbols_matching(RepoId("repo"), "ImGui Begin", limit=3)

    assert hits[0][0] is target
    assert symbols.queries == ['"imgui"* AND "begin"*', '"imgui"* OR "begin"*']


def test_single_token_search_does_not_repeat_the_same_fts_query() -> None:
    symbols = _Symbols([(_symbol("target", "Begin", "ImGui::Begin"), 1.0)])
    search = CodeSearch(symbols, object())  # type: ignore[arg-type]

    search.symbols_matching(RepoId("repo"), "Begin", limit=3)

    assert symbols.queries == ['"begin"*']


def test_fts_query_stays_broad_for_natural_language_fallback() -> None:
    assert to_fts_query("how does SessionManager reconnect?") == (
        '"how"* OR "does"* OR "sessionmanager"* OR "reconnect"*'
    )
