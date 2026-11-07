"""Reading Visual Studio solutions, projects and filters into the explorer view."""

from __future__ import annotations

from redsquirrel.ingest.solution import find_solutions, read_project, read_solution, solution_view

SLN = """
Microsoft Visual Studio Solution File, Format Version 12.00
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "APACEApp", "APACEApp\\APACEApp.vcxproj", "{11111111-1111-1111-1111-111111111111}"
EndProject
Project("{2150E333-8FDC-42A3-9474-1A3956D46DE8}") = "Plugins", "Plugins", "{22222222-2222-2222-2222-222222222222}"
EndProject
Project("{2150E333-8FDC-42A3-9474-1A3956D46DE8}") = "Cameras", "Cameras", "{33333333-3333-3333-3333-333333333333}"
EndProject
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "BaslerPlugin", "Plugins\\Basler\\BaslerPlugin.vcxproj", "{44444444-4444-4444-4444-444444444444}"
EndProject
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "Outside", "..\\Other\\Other.vcxproj", "{55555555-5555-5555-5555-555555555555}"
EndProject
Global
	GlobalSection(NestedProjects) = preSolution
		{33333333-3333-3333-3333-333333333333} = {22222222-2222-2222-2222-222222222222}
		{44444444-4444-4444-4444-444444444444} = {33333333-3333-3333-3333-333333333333}
	EndGlobalSection
EndGlobal
"""

PROJECT = """<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
    <ClCompile Include="src\\Axis.cpp" />
    <ClCompile Include="$(SolutionDir)Generated\\Version.cpp" />
    <ClInclude Include="src\\Axis.h" />
    <ClInclude Include="..\\Common\\Shared.h" />
    <None Include="README.md" />
  </ItemGroup>
</Project>
"""

FILTERS = """<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
    <ClCompile Include="src\\Axis.cpp"><Filter>Source Files\\Motion</Filter></ClCompile>
    <ClInclude Include="src\\axis.h"><Filter>Header Files</Filter></ClInclude>
  </ItemGroup>
</Project>
"""


def _repo(tmp_path):
    (tmp_path / "APACEApp" / "src").mkdir(parents=True)
    (tmp_path / "Plugins" / "Basler").mkdir(parents=True)
    (tmp_path / "build" / "nested").mkdir(parents=True)
    (tmp_path / "Common").mkdir()
    (tmp_path / "APACE.sln").write_text(SLN, encoding="utf-8")
    (tmp_path / "build" / "nested" / "Ignored.sln").write_text("", encoding="utf-8")
    (tmp_path / "APACEApp" / "APACEApp.vcxproj").write_text(PROJECT, encoding="utf-8")
    (tmp_path / "APACEApp" / "APACEApp.vcxproj.filters").write_text(FILTERS, encoding="utf-8")
    (tmp_path / "Plugins" / "Basler" / "BaslerPlugin.vcxproj").write_text("<Project/>", encoding="utf-8")
    return tmp_path


def test_finds_solutions_but_not_in_build_folders(tmp_path) -> None:
    assert find_solutions(_repo(tmp_path)) == ["APACE.sln"]


def test_projects_keep_their_solution_folders(tmp_path) -> None:
    solution = read_solution(_repo(tmp_path), "APACE.sln")
    assert [(p["name"], p["rel_path"], p["solution_folder"]) for p in solution["projects"]] == [
        ("APACEApp", "APACEApp/APACEApp.vcxproj", ""),
        ("BaslerPlugin", "Plugins/Basler/BaslerPlugin.vcxproj", "Plugins/Cameras"),
    ]   # the project outside the repository is left out


def test_project_files_get_their_filters(tmp_path) -> None:
    files = read_project(_repo(tmp_path), "APACEApp/APACEApp.vcxproj")
    assert files == [
        {"rel_path": "APACEApp/src/Axis.cpp", "filter": "Source Files/Motion"},
        {"rel_path": "APACEApp/src/Axis.h", "filter": "Header Files"},   # filter match ignores case
        {"rel_path": "Common/Shared.h", "filter": ""},
        {"rel_path": "APACEApp/README.md", "filter": ""},
    ]   # macro paths are skipped


def test_view_marks_indexed_files_and_lists_the_rest(tmp_path) -> None:
    view = solution_view(_repo(tmp_path), {"APACEApp/src/Axis.cpp", "tools/gen.py"})
    files = view["solutions"][0]["projects"][0]["files"]
    assert [f["indexed"] for f in files] == [True, False, False, False]
    assert view["loose"] == ["tools/gen.py"]


def test_view_file_stays_inside_the_repository(tmp_path) -> None:
    from types import SimpleNamespace

    import pytest

    from redsquirrel.services.core import CairnCore

    (tmp_path / "repo").mkdir()
    (tmp_path / "repo" / "notes.md").write_text("line one\nline two\n", encoding="utf-8")
    (tmp_path / "secret.txt").write_text("no", encoding="utf-8")
    core = CairnCore.__new__(CairnCore)
    core._container = SimpleNamespace(repository_service=SimpleNamespace(root=lambda _rid: tmp_path / "repo"))
    core.outline = lambda _repo, _path: []
    view = core.view_file("r", "notes.md")
    assert view["text"] == "line one\nline two\n" and view["spans"] == [] and not view["truncated"]
    with pytest.raises(ValueError):
        core.view_file("r", "../secret.txt")
