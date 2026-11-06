from __future__ import annotations

from redsquirrel.domain.ids import file_id, normalise_path, repo_id, symbol_id


def test_path_normalisation_is_windows_safe() -> None:
    assert normalise_path("Src\\Core\\Foo.cpp") == "src/core/foo.cpp"
    assert normalise_path("/src/core/foo.cpp/") == "src/core/foo.cpp"


def test_ids_are_deterministic() -> None:
    a = repo_id("C:/work/engine")
    b = repo_id("C:\\work\\Engine")
    assert a == b, "the same repository reached by two path spellings must be one repository"


def test_file_ids_differ_per_path() -> None:
    r = repo_id("C:/work/engine")
    assert file_id(r, "a.cpp") != file_id(r, "b.cpp")


def test_symbol_ids_separate_overloads_by_line() -> None:
    f = file_id(repo_id("C:/x"), "a.cpp")
    assert symbol_id(f, "Foo::bar", "method", 10) != symbol_id(f, "Foo::bar", "method", 40)
