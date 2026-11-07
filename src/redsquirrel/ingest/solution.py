"""Visual Studio solutions as the person sees them in Solution Explorer.

Reads ``.sln`` (projects and solution folders), ``.vcxproj`` (which files a project
has) and ``.vcxproj.filters`` (the folders those files are shown in). Standard
library only; nothing is executed or built. Paths in the result are
repository-relative with forward slashes.
"""

from __future__ import annotations

import os
import re
import xml.etree.ElementTree as ElementTree
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import Any

SOLUTION_FOLDER_TYPE = "2150E333-8FDC-42A3-9474-1A3956D46DE8"
ITEM_KINDS = ("ClCompile", "ClInclude", "None", "Text", "CustomBuild", "ResourceCompile", "Image", "Natvis")
SKIPPED_FOLDERS = {".git", ".vs", "build", "out", "bin", "obj", "x64", "Debug", "Release", "node_modules", "__pycache__"}

_PROJECT_LINE = re.compile(
    r'^Project\("\{(?P<type>[0-9A-Fa-f-]+)\}"\)\s*=\s*"(?P<name>[^"]*)",\s*"(?P<path>[^"]*)",\s*"\{(?P<id>[0-9A-Fa-f-]+)\}"')
_NESTED_LINE = re.compile(r'^\s*\{(?P<child>[0-9A-Fa-f-]+)\}\s*=\s*\{(?P<parent>[0-9A-Fa-f-]+)\}')


def _local(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def _relative(root: Path, base: PurePosixPath, windows_path: str) -> str | None:
    """A path written in a project or solution file, made repository-relative; None if outside."""
    joined = os.path.normpath(os.path.join(str(root / base), *PureWindowsPath(windows_path).parts))
    try:
        return Path(joined).resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return None


def find_solutions(root: Path, max_depth: int = 4) -> list[str]:
    """Repository-relative ``.sln`` files, shallowest first."""
    found: list[str] = []
    root = Path(root)
    for folder, folders, files in os.walk(root):
        depth = len(Path(folder).relative_to(root).parts)
        folders[:] = sorted(f for f in folders if f not in SKIPPED_FOLDERS and depth < max_depth)
        found += [(Path(folder) / name).relative_to(root).as_posix() for name in sorted(files) if name.endswith(".sln")]
    return sorted(found, key=lambda path: (path.count("/"), path))


def read_solution(root: Path, solution_path: str) -> dict[str, Any]:
    """Projects with the solution folder they sit in, e.g. ``Cameras/Basler``."""
    root = Path(root)
    base = PurePosixPath(solution_path).parent
    entries: dict[str, dict[str, Any]] = {}
    parents: dict[str, str] = {}
    in_nested = False
    text = (root / solution_path).read_text(encoding="utf-8-sig", errors="replace")
    for line in text.splitlines():
        match = _PROJECT_LINE.match(line)
        if match:
            entries[match["id"].upper()] = {"name": match["name"], "path": match["path"],
                                            "folder": match["type"].upper() == SOLUTION_FOLDER_TYPE}
            continue
        stripped = line.strip()
        if stripped.startswith("GlobalSection(NestedProjects)"):
            in_nested = True
        elif stripped.startswith("EndGlobalSection"):
            in_nested = False
        elif in_nested and (nested := _NESTED_LINE.match(line)):
            parents[nested["child"].upper()] = nested["parent"].upper()

    def folder_of(entry_id: str) -> str:
        names: list[str] = []
        parent = parents.get(entry_id)
        while parent and parent in entries and len(names) < 32:
            names.append(entries[parent]["name"])
            parent = parents.get(parent)
        return "/".join(reversed(names))

    projects = []
    for entry_id, entry in entries.items():
        if entry["folder"] or not entry["path"].lower().endswith(".vcxproj"):
            continue
        rel_path = _relative(root, base, entry["path"])
        if rel_path is not None:
            projects.append({"name": entry["name"], "rel_path": rel_path, "solution_folder": folder_of(entry_id)})
    projects.sort(key=lambda project: (project["solution_folder"].lower(), project["name"].lower()))
    return {"name": PurePosixPath(solution_path).stem, "rel_path": solution_path, "projects": projects}


def read_project(root: Path, project_path: str) -> list[dict[str, str]]:
    """The project's files with the Solution Explorer folder (filter) each is shown in."""
    root = Path(root)
    base = PurePosixPath(project_path).parent
    filters: dict[str, str] = {}
    filters_file = root / (project_path + ".filters")
    if filters_file.is_file():
        for element in ElementTree.parse(filters_file).getroot().iter():
            include = element.get("Include")
            if include and _local(element.tag) in ITEM_KINDS:
                child = next((c for c in element if _local(c.tag) == "Filter"), None)
                if child is not None and child.text:
                    filters[include.lower()] = child.text.replace("\\", "/")

    files: list[dict[str, str]] = []
    seen: set[str] = set()
    for element in ElementTree.parse(root / project_path).getroot().iter():
        include = element.get("Include")
        if not include or _local(element.tag) not in ITEM_KINDS or "$(" in include or "*" in include:
            continue
        rel_path = _relative(root, base, include)
        if rel_path is None or rel_path in seen:
            continue
        seen.add(rel_path)
        files.append({"rel_path": rel_path, "filter": filters.get(include.lower(), "")})
    return files


def solution_view(root: Path, indexed: set[str]) -> dict[str, Any]:
    """Every solution in the repository, its projects and files, plus indexed files no project lists."""
    root = Path(root)
    solutions = []
    listed: set[str] = set()
    for solution_path in find_solutions(root):
        try:
            solution = read_solution(root, solution_path)
        except OSError:
            continue
        for project in solution["projects"]:
            try:
                project["files"] = [{**file, "indexed": file["rel_path"] in indexed}
                                    for file in read_project(root, project["rel_path"])]
            except (OSError, ElementTree.ParseError):
                project["files"] = []
                project["error"] = "could not read the project file"
            listed.update(file["rel_path"] for file in project["files"])
        solutions.append(solution)
    loose = sorted(path for path in indexed if path not in listed)
    return {"solutions": solutions, "loose": loose}
