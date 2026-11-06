"""Which files are worth indexing.

Windows-shaped defaults: ``.vs``, ``x64``, ``Debug``, ``Release`` and
``vcpkg_installed`` are excluded because indexing build output on an MSVC tree
roughly doubles the file count and adds nothing an engineer would ask about.
"""

from __future__ import annotations

import fnmatch
from pathlib import Path

from redsquirrel.domain.models import Language

_EXT_LANGUAGE: dict[str, Language] = {
    ".c": Language.C,
    ".cc": Language.CPP,
    ".cpp": Language.CPP,
    ".cxx": Language.CPP,
    ".c++": Language.CPP,
    ".ixx": Language.CPP,
    ".cppm": Language.CPP,
    ".h": Language.HEADER,
    ".hh": Language.HEADER,
    ".hpp": Language.HEADER,
    ".hxx": Language.HEADER,
    ".inl": Language.HEADER,
}

_DOC_EXTENSIONS: dict[str, Language] = {
    ".md": Language.DOC, ".markdown": Language.DOC, ".rst": Language.DOC,
    ".txt": Language.DOC, ".adoc": Language.DOC, ".asciidoc": Language.DOC,
    ".cmake": Language.BUILD, ".sln": Language.BUILD, ".vcxproj": Language.BUILD,
    ".props": Language.BUILD, ".pri": Language.BUILD, ".pro": Language.BUILD,
}

_DOC_FILENAMES: dict[str, Language] = {
    "cmakelists.txt": Language.BUILD, "makefile": Language.BUILD,
    "gnumakefile": Language.BUILD, "meson.build": Language.BUILD,
    "build.bat": Language.BUILD, "build.sh": Language.BUILD,
    "readme": Language.DOC, "install": Language.DOC, "changelog": Language.DOC,
}


def language_for(path: Path) -> Language:
    """``.h`` maps to HEADER, not C: on a C++ codebase a ``.h`` is far more
    often C++ than C, and the tree-sitter C++ grammar parses both."""
    name = path.name.lower()
    if name in _DOC_FILENAMES:
        return _DOC_FILENAMES[name]
    suffix = path.suffix.lower()
    if suffix in _EXT_LANGUAGE:
        return _EXT_LANGUAGE[suffix]
    return _DOC_EXTENSIONS.get(suffix, Language.UNKNOWN)


def is_document(language: Language) -> bool:
    return language in (Language.DOC, Language.BUILD)


class IgnoreRules:
    """Include by extension, then exclude by directory and by path pattern.

    Directory names alone are not enough on a real tree. Generated code is
    usually written *beside* the source that generates it - ``msg.pb.cc`` next
    to ``msg.proto``, ``moc_widget.cpp`` next to ``widget.cpp`` - so it cannot
    be excluded by directory without excluding the real code with it. Those need
    a path pattern, which is what ``exclude_globs`` is for.

    Indexing generated code is not merely wasteful. Every generated file
    declares more classes with methods called ``init`` and ``reset``, which is
    exactly the population that makes name resolution ambiguous for the code
    someone actually wants to ask about.
    """

    def __init__(self, include_globs: list[str], exclude_dirs: list[str],
                 exclude_globs: list[str] | None = None,
                 doc_globs: list[str] | None = None) -> None:
        # Documents are a second include list rather than more entries in the
        # first, because everything downstream needs to tell them apart: they
        # are not parsed, not resolved, and not written to the graph.
        self.include_globs = list(include_globs) + list(doc_globs or [])
        self.exclude_dirs = {d.lower() for d in exclude_dirs}
        self.exclude_globs = [g.lower() for g in (exclude_globs or [])]

    def skip_dir(self, name: str) -> bool:
        return name.lower() in self.exclude_dirs or name.startswith(".")

    def accept_file(self, rel_path: str) -> bool:
        lowered = rel_path.replace("\\", "/").lower()
        if not any(self._matches(lowered, glob.lower()) for glob in self.include_globs):
            return False
        return not any(self._matches(lowered, glob) for glob in self.exclude_globs)

    @staticmethod
    def _matches(rel_path: str, pattern: str) -> bool:
        """Match ``**/`` against zero directories as users expect.

        Python's ``fnmatch`` treats the slash in ``**/*.cpp`` literally, so it
        matches ``src/a.cpp`` but not root-level ``a.cpp``. Repository globs
        conventionally use ``**/`` to mean *zero or more* directories. Apply
        the zero-directory form explicitly while retaining normal ``fnmatch``
        behavior for nested paths.
        """
        return fnmatch.fnmatch(rel_path, pattern) or (
            pattern.startswith("**/") and fnmatch.fnmatch(rel_path, pattern[3:])
        )
