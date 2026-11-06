"""libclang parser and compile-database aware hybrid C++ backend."""

from __future__ import annotations

from pathlib import Path
from typing import Any

from cairn.domain.ir import (
    CallSiteIR,
    InheritIR,
    ParsedFile,
    ParseDiagnostic,
    SourceSpan,
    SymbolIR,
)
from cairn.domain.models import Language, SymbolKind
from cairn.ingest.parsers.base import register_parser
from cairn.logging import get_logger
from cairn.ingest.parsers.treesitter_cpp import TreeSitterCppParser

log = get_logger(__name__)

BACKEND_NAME = "libclang"

_CINDEX_MISSING_LOGGED = False


def _cindex() -> Any | None:
    """The libclang binding, or None when it is not installed.

    `libclang` is an OPTIONAL extra (`pip install -e ".[libclang]"`), but the
    default parser backend is `hybrid`, which constructs this parser. Importing
    at call sites without this guard means the default configuration raises
    ModuleNotFoundError on any repository that happens to contain a
    compile_commands.json - which is precisely the repository hybrid is for.

    The rest of the system already treats a missing capability as degradation
    rather than failure: a graph write that fails leaves the index usable, and a
    file that will not parse is recorded as partial. An absent optional
    dependency belongs in that category, not in a traceback.
    """
    global _CINDEX_MISSING_LOGGED
    try:
        from clang import cindex
        return cindex
    except ImportError:
        if not _CINDEX_MISSING_LOGGED:
            _CINDEX_MISSING_LOGGED = True
            log.warning(
                "libclang is not installed, so compiler-exact parsing is off and "
                "every file is parsed with tree-sitter. Install it with "
                'pip install -e ".[libclang]", or set index.parser_backend to '
                '"treesitter" to stop looking for it.'
            )
        return None
HYBRID_BACKEND_NAME = "hybrid"


def find_compile_database(root: Path) -> Path | None:
    direct = root / "compile_commands.json"
    if direct.is_file():
        return direct
    candidates = sorted(
        root.glob("build*/compile_commands.json"),
        key=lambda path: path.stat().st_mtime_ns,
        reverse=True,
    )
    return candidates[0] if candidates else None


def _span(cursor: Any) -> SourceSpan:
    return SourceSpan(
        cursor.extent.start.line or cursor.location.line or 1,
        cursor.extent.start.column or 0,
        cursor.extent.end.line or cursor.location.line or 1,
        cursor.extent.end.column or 0,
    )


def _qualified_name(cursor: Any) -> str:
    parts = [cursor.spelling or cursor.displayname.split("(", 1)[0]]
    parent = cursor.semantic_parent
    while parent is not None and getattr(parent.kind, "name", "") != "TRANSLATION_UNIT":
        if parent.spelling:
            parts.append(parent.spelling)
        parent = parent.semantic_parent
    return "::".join(reversed([part for part in parts if part]))


class LibclangCppParser:
    name = BACKEND_NAME
    version = "1"

    def __init__(self, root: Path | None = None, compile_db_path: Path | None = None) -> None:
        self.root = (root or Path.cwd()).resolve()
        self.compile_db_path = compile_db_path or find_compile_database(self.root)
        self._commands: dict[str, tuple[list[str], Path]] = {}
        if self.compile_db_path:
            self._load_commands(self.compile_db_path)

    def _load_commands(self, path: Path) -> None:
        cindex = _cindex()
        if cindex is None:
            # No commands loaded means has_command() is False for everything,
            # which routes the whole repository to tree-sitter. That is the
            # correct degraded behaviour and needs no other branch.
            return
        database = cindex.CompilationDatabase.fromDirectory(str(path.parent))
        for command in database.getAllCompileCommands():
            filename = str(Path(command.filename).resolve()).lower()
            arguments = [str(arg) for arg in command.arguments]
            self._commands[filename] = (arguments, Path(command.directory))

    def has_command(self, rel_path: str) -> bool:
        if Path(rel_path).suffix.lower() in (".ixx", ".cppm"):
            return False
        command = self._commands.get(str((self.root / rel_path).resolve()).lower())
        if command is None:
            return False
        # Clang 18's C API can spend minutes trying to consume MSVC IFC state.
        # Module interfaces/importers stay on tree-sitter; ordinary translation
        # units still receive compiler-exact calls, overloads and inheritance.
        lowered = " ".join(command[0]).lower()
        return not any(flag in lowered for flag in ("/ifcsearchdir", "/reference ", "/interface"))

    def supports(self, language: Language) -> bool:
        return language in (Language.C, Language.CPP, Language.HEADER)

    def parse(self, rel_path: str, source: bytes, language: Language) -> ParsedFile:
        out = ParsedFile(
            rel_path=rel_path, language=language, backend=self.name, parser_version=self.version
        )
        absolute = (self.root / rel_path).resolve()
        command = self._commands.get(str(absolute).lower())
        if command is None:
            out.diagnostics.append(ParseDiagnostic(0, "no compile command for file"))
            return out
        try:
            cindex = _cindex()
            if cindex is None:
                return out

            args = self._sanitize_arguments(command[0], absolute, command[1])
            options = (
                cindex.TranslationUnit.PARSE_DETAILED_PROCESSING_RECORD
                | cindex.TranslationUnit.PARSE_INCOMPLETE
            )
            translation_unit = cindex.Index.create().parse(
                str(absolute), args=args,
                unsaved_files=[(str(absolute), source.decode("utf-8", errors="replace"))],
                options=options,
            )
            self._visit(translation_unit.cursor, absolute, out, enclosing=None)
            for diagnostic in translation_unit.diagnostics:
                if diagnostic.severity >= cindex.Diagnostic.Error:
                    out.diagnostics.append(ParseDiagnostic(
                        diagnostic.location.line or 0, f"libclang: {diagnostic.spelling}"
                    ))
        except Exception as exc:  # noqa: BLE001 - one bad TU must not stop indexing
            out.diagnostics.append(ParseDiagnostic(0, f"libclang failed: {exc}"))
        return out

    @staticmethod
    def _sanitize_arguments(arguments: list[str], source_path: Path, directory: Path) -> list[str]:
        if not arguments:
            return ["-std=c++20"]
        compiler = Path(arguments[0].strip('"')).name.lower()
        is_msvc = compiler in ("cl", "cl.exe")
        args: list[str] = []
        skip_next = False
        for raw in arguments[1:]:
            arg = raw.strip('"')
            if skip_next:
                skip_next = False
                continue
            lower = arg.lower()
            if is_msvc and lower == "--driver-mode=cl":
                continue
            if lower in ("-o", "/fo", "/fd", "/fe", "/ifcoutput", "/sourcedependencies"):
                skip_next = True
                continue
            if lower in ("-c", "/c", "/showincludes", "/nologo", "/fs"):
                continue
            if arg.startswith("@") and lower.endswith(".modmap"):
                # CMake's MSVC dependency scanner generates an IFC response
                # file. Feeding it to libclang 18 can make parsing effectively
                # unbounded even for a tiny non-module translation unit.
                continue
            if is_msvc and lower == "/tp":
                args.extend(("-x", "c++"))
                continue
            if is_msvc and lower.startswith("/d") and len(arg) > 2:
                args.append("-D" + arg[2:])
                continue
            if lower.startswith(("/fo", "/fd", "/fe", "/ifcoutput")):
                continue
            try:
                if Path(arg).resolve() == source_path:
                    continue
            except OSError:
                pass
            if lower.startswith("/i") and len(arg) > 2:
                include = Path(arg[2:])
                if not include.is_absolute():
                    include = (directory / include).resolve()
                arg = "-I" + str(include)
            if is_msvc and lower.startswith(("/std:", "-std:")):
                arg = "-std=" + arg.split(":", 1)[1]
            elif is_msvc and arg.startswith("/") or is_msvc and lower == "-md":
                continue
            args.append(arg)
        if is_msvc:
            args[:0] = [
                "-fms-extensions", "-fdelayed-template-parsing", "-nostdinc", "-nostdinc++",
            ]
            args.append("-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH")
        if not any("std:" in arg or arg.startswith("-std=") for arg in args):
            args.append("-std=c++20")
        return args

    def _visit(
        self, cursor: Any, source_path: Path, out: ParsedFile, enclosing: str | None
    ) -> None:
        cindex = _cindex()
        if cindex is None:
            return None

        location_file = cursor.location.file
        same_file = location_file is not None and Path(location_file.name).resolve() == source_path
        kind = cursor.kind
        next_enclosing = enclosing
        class_kinds = {
            cindex.CursorKind.CLASS_DECL: SymbolKind.CLASS,
            cindex.CursorKind.STRUCT_DECL: SymbolKind.STRUCT,
            cindex.CursorKind.CLASS_TEMPLATE: SymbolKind.TEMPLATE,
        }
        function_kinds = {
            cindex.CursorKind.FUNCTION_DECL, cindex.CursorKind.CXX_METHOD,
            cindex.CursorKind.CONSTRUCTOR, cindex.CursorKind.DESTRUCTOR,
            cindex.CursorKind.FUNCTION_TEMPLATE,
        }

        if same_file and cursor.spelling and kind in class_kinds:
            qname = _qualified_name(cursor)
            out.symbols.append(SymbolIR(
                kind=class_kinds[kind], name=cursor.spelling, qualified_name=qname,
                span=_span(cursor), signature=cursor.displayname,
                parent_qualified_name=qname.rsplit("::", 1)[0] if "::" in qname else None,
                is_definition=cursor.is_definition(),
            ))
        elif same_file and cursor.spelling and kind in function_kinds:
            qname = _qualified_name(cursor)
            method_kinds = {
                cindex.CursorKind.CXX_METHOD, cindex.CursorKind.CONSTRUCTOR,
                cindex.CursorKind.DESTRUCTOR,
            }
            symbol_kind = (
                SymbolKind.METHOD if kind in method_kinds
                else SymbolKind.TEMPLATE if kind == cindex.CursorKind.FUNCTION_TEMPLATE
                else SymbolKind.FUNCTION
            )
            out.symbols.append(SymbolIR(
                kind=symbol_kind, name=cursor.spelling, qualified_name=qname,
                span=_span(cursor), signature=cursor.displayname,
                parent_qualified_name=qname.rsplit("::", 1)[0] if "::" in qname else None,
                is_definition=cursor.is_definition(),
            ))
            if cursor.is_definition():
                next_enclosing = qname
        elif same_file and kind == cindex.CursorKind.CALL_EXPR:
            referenced = cursor.referenced
            resolved = _qualified_name(referenced) if referenced and referenced.spelling else None
            written = cursor.spelling or (referenced.spelling if referenced else "")
            if written:
                out.call_sites.append(CallSiteIR(
                    callee_name=written, enclosing_qualified_name=enclosing,
                    line=cursor.location.line or 0,
                    arg_count=len(list(cursor.get_arguments())),
                    resolved_qualified_name=resolved,
                ))
        elif same_file and kind == cindex.CursorKind.CXX_BASE_SPECIFIER:
            parent, referenced = cursor.semantic_parent, cursor.referenced
            if parent and referenced:
                out.inherits.append(InheritIR(
                    derived_qualified_name=_qualified_name(parent),
                    base_name=_qualified_name(referenced),
                    access=str(cursor.access_specifier.name).lower(),
                    line=cursor.location.line or 0,
                ))
        elif same_file and kind == cindex.CursorKind.MACRO_DEFINITION and cursor.spelling:
            out.symbols.append(SymbolIR(
                kind=SymbolKind.MACRO, name=cursor.spelling, qualified_name=cursor.spelling,
                span=_span(cursor), signature=f"#define {cursor.spelling}", is_definition=True,
            ))

        concept_kind = getattr(cindex.CursorKind, "CONCEPT_DECL", None)
        if same_file and concept_kind is not None and kind == concept_kind and cursor.spelling:
            out.symbols.append(SymbolIR(
                kind=SymbolKind.CONCEPT, name=cursor.spelling,
                qualified_name=_qualified_name(cursor), span=_span(cursor),
                signature=cursor.displayname, is_definition=True,
            ))
        for child in cursor.get_children():
            self._visit(child, source_path, out, next_enclosing)


class HybridCppParser:
    """Use compiler facts where available and tree-sitter everywhere else."""

    name = HYBRID_BACKEND_NAME
    version = "1"

    def __init__(self, root: Path | None = None, compile_db_path: Path | None = None) -> None:
        self.tree = TreeSitterCppParser()
        self.clang = LibclangCppParser(root=root, compile_db_path=compile_db_path)

    def supports(self, language: Language) -> bool:
        return self.tree.supports(language)

    def parse(self, rel_path: str, source: bytes, language: Language) -> ParsedFile:
        tree = self.tree.parse(rel_path, source, language)
        if not self.clang.has_command(rel_path):
            tree.backend = "hybrid:treesitter"
            return tree
        clang = self.clang.parse(rel_path, source, language)
        if not clang.symbols:
            tree.backend = "hybrid:treesitter-fallback"
            tree.diagnostics.extend(clang.diagnostics[:3])
            return tree
        clang.includes = tree.includes
        resolved_calls = {
            (call.line, call.callee_name, call.enclosing_qualified_name):
                call.resolved_qualified_name
            for call in clang.call_sites
            if call.resolved_qualified_name
        }
        clang.call_sites = tree.call_sites
        for call in clang.call_sites:
            call.resolved_qualified_name = resolved_calls.get(
                (call.line, call.callee_name, call.enclosing_qualified_name)
            )
        if not clang.inherits:
            clang.inherits = tree.inherits
        clang.variables = tree.variables
        clang.references = tree.references
        clang.backend = "hybrid:libclang"
        seen = {(symbol.kind, symbol.qualified_name, symbol.span.start_line)
                for symbol in clang.symbols}
        for symbol in tree.symbols:
            key = (symbol.kind, symbol.qualified_name, symbol.span.start_line)
            if key not in seen and symbol.kind in {
                SymbolKind.MODULE, SymbolKind.CONCEPT, SymbolKind.MACRO
            }:
                clang.symbols.append(symbol)
                seen.add(key)
        return clang


register_parser(BACKEND_NAME, LibclangCppParser)
register_parser(HYBRID_BACKEND_NAME, HybridCppParser)
