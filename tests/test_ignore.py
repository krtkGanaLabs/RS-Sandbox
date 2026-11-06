from __future__ import annotations

from pathlib import Path

from redsquirrel.config import IndexSettings
from redsquirrel.domain.models import Language
from redsquirrel.ingest.ignore import IgnoreRules, language_for


def _default_rules() -> IgnoreRules:
    settings = IndexSettings()
    return IgnoreRules(
        settings.include_globs,
        settings.exclude_dirs,
        settings.exclude_globs,
    )


def test_recursive_include_globs_also_match_repository_root() -> None:
    rules = _default_rules()

    assert rules.accept_file("imgui.cpp")
    assert rules.accept_file("src/imgui.cpp")
    assert rules.accept_file(r"src\imgui.cpp")
    assert rules.accept_file("engine.ixx")
    assert rules.accept_file("modules/scheduler.cppm")
    assert not rules.accept_file("README.md")


def test_cpp20_module_interfaces_are_cpp_sources() -> None:
    assert language_for(Path("engine.ixx")) is Language.CPP
    assert language_for(Path("scheduler.CPPM")) is Language.CPP


def test_recursive_exclude_globs_also_match_repository_root() -> None:
    rules = _default_rules()

    assert not rules.accept_file("messages.pb.cc")
    assert not rules.accept_file("generated/messages.pb.cc")
    assert not rules.accept_file("moc_window.cpp")
    assert rules.accept_file("window.cpp")
