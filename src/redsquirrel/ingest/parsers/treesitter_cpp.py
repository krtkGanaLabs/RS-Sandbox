"""tree-sitter C/C++ symbol and relationship extraction.

Chosen for V1 because it needs no compile database, no include paths and no
MSVC dialect flags, parses files that do not compile, and runs at roughly a
millisecond per file. See docs/architecture.md for the full trade-off.

Known and accepted limits, all of which the resolver compensates for by scoring
edges rather than asserting them:

* Overloads are distinguished by line, not by parameter types.
* Templates are parsed structurally; specialisations collapse to one symbol.
* ``auto`` and dependent types are not resolved, so a call through a variable
  yields a receiver *hint*, not a type.
* Macros are not expanded. Code hidden behind ``#ifdef`` still parses, since
  tree-sitter keeps preprocessor branches in the tree.
"""

from __future__ import annotations

import re
from typing import Any

from redsquirrel.domain.ir import (
    CallSiteIR,
    IncludeIR,
    InheritIR,
    ParseDiagnostic,
    ParsedFile,
    SourceSpan,
    SymbolIR,
    VariableIR,
    ReferenceIR,
)
from redsquirrel.domain.models import Language, SymbolKind
from redsquirrel.ingest.parsers.base import register_parser
from redsquirrel.logging import get_logger

log = get_logger(__name__)

BACKEND_NAME = "treesitter"

_DECLARATOR_WRAPPERS = {
    "pointer_declarator", "reference_declarator", "parenthesized_declarator",
    "array_declarator", "init_declarator",
}
_NAME_NODES = {
    "identifier", "field_identifier", "qualified_identifier", "type_identifier",
    "destructor_name", "operator_name", "primitive_type",
}


_IDENTIFIER = re.compile(r"^[A-Za-z_~][A-Za-z0-9_]*$")


def _clean_symbol_name(written: str) -> str:
    """Recover the symbol name when the grammar could not split type from name.

    Without a preprocessor, tree-sitter cannot know that ``IMGUI_CDECL`` is a
    calling convention or that ``VkDescriptorSet`` is a type, so for

        static int IMGUI_CDECL ChildWindowComparer(...)
        VkDescriptorSet  ImGui_ImplVulkan_AddTexture(...)

    it hands back a "name" spanning both tokens. That is worse than dropping the
    symbol: the function is indexed under a name nobody will ever search for,
    and every call to its real name fails to resolve against it.

    A C++ symbol name is one identifier, so whitespace inside one is proof the
    split went wrong and the trailing token is the name. Operator overloads are
    the exception - ``operator ==`` contains a legitimate space - and are left
    exactly as written.
    """
    written = written.strip()
    if not written or _IDENTIFIER.match(written) or "::" in written:
        return written
    if written.startswith("operator"):
        return written
    tail = written.split()[-1]
    return tail if _IDENTIFIER.match(tail) else written


def _text(source: bytes, node: Any) -> str:
    return source[node.start_byte : node.end_byte].decode("utf-8", errors="replace")


def _span(node: Any) -> SourceSpan:
    return SourceSpan(
        start_line=node.start_point[0] + 1,
        start_col=node.start_point[1],
        end_line=node.end_point[0] + 1,
        end_col=node.end_point[1],
    )


def _clean_type(text: str) -> str:
    """Reduce a written type to a name that could match a class.

    ``const std::shared_ptr<ns::Foo>&`` is not a lookup key; ``ns::Foo`` might
    be. Qualifiers, pointers and references are stripped, and a single template
    argument is unwrapped because smart pointers and containers are how most
    members are actually declared. Anything left that is a builtin is dropped -
    ``int`` owns no methods.
    """
    text = text.strip()
    for qualifier in ("const ", "volatile ", "mutable ", "static ", "constexpr ", "inline "):
        while text.startswith(qualifier):
            text = text[len(qualifier):].strip()
    if "<" in text and text.rstrip(" *&").endswith(">"):
        inner = text[text.index("<") + 1 : text.rstrip(" *&").rindex(">")]
        # Only unwrap a single argument; `map<K,V>` has no one owning type.
        if "," not in inner:
            text = inner.strip()
    text = text.rstrip(" *&")
    text = text.strip()
    if not text or text in _BUILTIN_TYPES:
        return ""
    return text


_BUILTIN_TYPES = {
    "void", "bool", "char", "signed", "unsigned", "short", "int", "long",
    "float", "double", "auto", "size_t", "std::size_t", "int8_t", "int16_t",
    "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    "std::string", "string",
}


def _qualify(scope: list[str], name: str) -> str:
    if "::" in name:
        # Already qualified at the definition site, e.g. `void Foo::bar()`.
        return "::".join([*scope, name]) if scope else name
    return "::".join([*scope, name]) if scope else name


class TreeSitterCppParser:
    name = BACKEND_NAME
    version = "1"

    def __init__(self, **_options: object) -> None:
        self._parser = self._build_parser()

    @staticmethod
    def _build_parser() -> Any:
        import tree_sitter_cpp
        from tree_sitter import Language as TSLanguage
        from tree_sitter import Parser as TSParser

        lang = TSLanguage(tree_sitter_cpp.language())
        try:
            return TSParser(lang)  # tree-sitter >= 0.22
        except TypeError:  # pragma: no cover - older binding
            parser = TSParser()
            parser.set_language(lang)
            return parser

    def supports(self, language: Language) -> bool:
        return language in (Language.C, Language.CPP, Language.HEADER)

    def parse(self, rel_path: str, source: bytes, language: Language) -> ParsedFile:
        out = ParsedFile(
            rel_path=rel_path, language=language,
            backend=self.name, parser_version=self.version,
        )
        try:
            tree = self._parser.parse(source)
        except Exception as exc:  # pragma: no cover - defensive
            out.diagnostics.append(ParseDiagnostic(line=0, message=f"parse failed: {exc}"))
            return out

        self._visit(tree.root_node, source, out, scope=[], enclosing_fn=None)
        self._augment_modern_cpp(source, out)

        if tree.root_node.has_error:
            out.diagnostics.append(
                ParseDiagnostic(line=0, message=self._describe_errors(tree.root_node, source))
            )
        return out

    @staticmethod
    def _augment_modern_cpp(source: bytes, out: ParsedFile) -> None:
        """Index declarations the current tree-sitter grammar does not expose
        as ordinary class/function nodes: modules, concepts and macros."""
        text = source.decode("utf-8", errors="replace")
        existing = {(symbol.kind, symbol.qualified_name, symbol.span.start_line)
                    for symbol in out.symbols}
        patterns = (
            (SymbolKind.MODULE, r"^\s*(?:export\s+)?module\s+([A-Za-z_]\w*(?:[.:][A-Za-z_]\w*)*)\s*;"),
            (SymbolKind.CONCEPT, r"^\s*(?:template\s*<[^;]+>\s*)?concept\s+([A-Za-z_]\w*)\s*="),
            (SymbolKind.MACRO, r"^\s*#\s*define\s+([A-Za-z_]\w*)"),
        )
        for kind, pattern in patterns:
            for match in re.finditer(pattern, text, flags=re.MULTILINE):
                line = text.count("\n", 0, match.start()) + 1
                name = match.group(1)
                key = (kind, name, line)
                if key in existing:
                    continue
                out.symbols.append(SymbolIR(
                    kind=kind,
                    name=name,
                    qualified_name=name,
                    span=SourceSpan(line, 0, line, len(match.group(0))),
                    signature=match.group(0).strip(),
                    is_definition=True,
                ))
        TreeSitterCppParser._recover_exported_namespace_scopes(text, out)

    @staticmethod
    def _recover_exported_namespace_scopes(text: str, out: ParsedFile) -> None:
        """Restore scopes hidden by tree-sitter's C++ module error recovery.

        Current tree-sitter-cpp versions parse declarations inside
        ``export namespace x { ... }`` but can discard the namespace wrapper.
        The source ranges are deterministic, so qualify only IR entries whose
        declaration/call line lies inside a recovered namespace body.
        """
        namespace_pattern = re.compile(
            r"\b(?:export\s+)?namespace\s+([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)\s*\{"
        )
        ranges: list[tuple[int, int, int, str]] = []
        for match in namespace_pattern.finditer(text):
            opening = text.find("{", match.start(), match.end())
            closing = TreeSitterCppParser._matching_brace(text, opening)
            if closing < 0:
                continue
            parent = next(
                (item for item in reversed(ranges) if item[0] < opening < item[1]),
                None,
            )
            written_name = match.group(1)
            qualified_name = written_name
            if parent is not None and "::" not in written_name:
                qualified_name = f"{parent[3]}::{written_name}"
            end_line = text.count("\n", 0, closing) + 1
            ranges.append((opening, closing, end_line, qualified_name))

        def namespace_for(line: int) -> str | None:
            candidates = [
                item for item in ranges
                if text.count("\n", 0, item[0]) + 1 <= line <= item[2]
            ]
            return candidates[-1][3] if candidates else None

        def qualify(name: str | None, namespace: str | None) -> str | None:
            if not name or not namespace or name == namespace or name.startswith(f"{namespace}::"):
                return name
            return f"{namespace}::{name}"

        for symbol in out.symbols:
            if symbol.kind in (SymbolKind.MODULE, SymbolKind.MACRO):
                continue
            namespace = namespace_for(symbol.span.start_line)
            symbol.qualified_name = qualify(symbol.qualified_name, namespace) or symbol.qualified_name
            symbol.parent_qualified_name = qualify(symbol.parent_qualified_name, namespace)
        for call in out.call_sites:
            call.enclosing_qualified_name = qualify(
                call.enclosing_qualified_name, namespace_for(call.line)
            )
        for inheritance in out.inherits:
            inheritance.derived_qualified_name = qualify(
                inheritance.derived_qualified_name, namespace_for(inheritance.line)
            ) or inheritance.derived_qualified_name
        for variable in out.variables:
            variable.scope_qualified_name = qualify(
                variable.scope_qualified_name, namespace_for(variable.line)
            )
        for reference in out.references:
            reference.enclosing_qualified_name = qualify(
                reference.enclosing_qualified_name, namespace_for(reference.line)
            )

    @staticmethod
    def _matching_brace(text: str, opening: int) -> int:
        """Return the matching brace, ignoring braces in comments and strings."""
        if opening < 0:
            return -1
        depth = 0
        index = opening
        quote: str | None = None
        while index < len(text):
            char = text[index]
            following = text[index + 1] if index + 1 < len(text) else ""
            if quote:
                if char == "\\":
                    index += 2
                    continue
                if char == quote:
                    quote = None
            elif char in ('"', "'"):
                quote = char
            elif char == "/" and following == "/":
                newline = text.find("\n", index + 2)
                index = len(text) if newline < 0 else newline
                continue
            elif char == "/" and following == "*":
                comment_end = text.find("*/", index + 2)
                index = len(text) if comment_end < 0 else comment_end + 2
                continue
            elif char == "{":
                depth += 1
            elif char == "}":
                depth -= 1
                if depth == 0:
                    return index
            index += 1
        return -1

    # ------------------------------------------------------------------ walk
    def _visit(
        self, node: Any, src: bytes, out: ParsedFile, scope: list[str], enclosing_fn: str | None
    ) -> None:
        kind = node.type

        if kind == "preproc_include":
            self._on_include(node, src, out)
            return

        if kind == "namespace_definition":
            name_node = node.child_by_field_name("name")
            inner = [*scope, _text(src, name_node)] if name_node else scope
            self._children(node, src, out, inner, enclosing_fn)
            return

        if kind in ("class_specifier", "struct_specifier"):
            self._on_class(node, src, out, scope, kind)
            name_node = node.child_by_field_name("name")
            inner = [*scope, _text(src, name_node)] if name_node else scope
            body = node.child_by_field_name("body")
            if body is not None:
                self._children(body, src, out, inner, enclosing_fn)
            return

        if kind == "function_definition":
            qname = self._on_function(node, src, out, scope, is_definition=True)
            body = node.child_by_field_name("body")
            if body is not None:
                self._children(body, src, out, scope, qname or enclosing_fn)
            return

        if kind in ("declaration", "field_declaration"):
            # A prototype: `void doThing(int);`. Recorded so header-only names
            # resolve, but marked is_definition=False so definitions win.
            if self._find_function_declarator(node) is not None:
                self._on_function(node, src, out, scope, is_definition=False)
                return
            # Otherwise it is a variable, and its written type is what lets a
            # call through it be resolved later.
            self._on_variable(node, src, out, scope, enclosing_fn,
                              is_member=(kind == "field_declaration"))
            return

        if kind == "call_expression":
            self._on_call(node, src, out, enclosing_fn)
            # fall through: arguments may contain nested calls

        self._children(node, src, out, scope, enclosing_fn)

    def _children(
        self, node: Any, src: bytes, out: ParsedFile, scope: list[str], enclosing_fn: str | None
    ) -> None:
        for child in node.named_children:
            self._visit(child, src, out, scope, enclosing_fn)

    # --------------------------------------------------------------- handlers
    def _on_include(self, node: Any, src: bytes, out: ParsedFile) -> None:
        path_node = node.child_by_field_name("path")
        if path_node is None:
            return
        raw = _text(src, path_node).strip()
        is_system = raw.startswith("<")
        target = raw.strip("<>\"")
        out.includes.append(
            IncludeIR(target=target, is_system=is_system, line=node.start_point[0] + 1)
        )

    def _on_class(
        self, node: Any, src: bytes, out: ParsedFile, scope: list[str], node_kind: str
    ) -> None:
        name_node = node.child_by_field_name("name")
        if name_node is None:
            return  # anonymous struct; nothing to reference
        name = _clean_symbol_name(_text(src, name_node))
        qname = _qualify(scope, name)
        for child in node.named_children:
            if child.type == "base_class_clause":
                self._collect_types(child, src, out, qname)
        out.symbols.append(
            SymbolIR(
                kind=SymbolKind.CLASS if node_kind == "class_specifier" else SymbolKind.STRUCT,
                name=name,
                qualified_name=qname,
                span=_span(node),
                parent_qualified_name="::".join(scope) or None,
                is_definition=node.child_by_field_name("body") is not None,
            )
        )
        for child in node.named_children:
            if child.type == "base_class_clause":
                for base in child.named_children:
                    if base.type in _NAME_NODES:
                        out.inherits.append(
                            InheritIR(
                                derived_qualified_name=qname,
                                base_name=_text(src, base),
                                access="public",
                                line=child.start_point[0] + 1,
                            )
                        )

    def _on_function(
        self, node: Any, src: bytes, out: ParsedFile, scope: list[str], is_definition: bool
    ) -> str | None:
        declarator = self._find_function_declarator(node)
        if declarator is None:
            return None
        name_node = self._declarator_name(declarator)
        if name_node is None:
            return None
        written = _clean_symbol_name(_text(src, name_node))
        qname = _qualify(scope, written)
        is_method = "::" in written or bool(scope)
        params = declarator.child_by_field_name("parameters")
        enclosing_for_types = qname if is_definition else None
        self._collect_types(node.child_by_field_name("type"), src, out, enclosing_for_types)
        self._collect_types(params, src, out, enclosing_for_types)
        signature = _text(src, node)[:300] if is_definition else _text(src, node)
        if params is not None:
            ret = node.child_by_field_name("type")
            signature = f"{_text(src, ret) + ' ' if ret else ''}{written}{_text(src, params)}"
        out.symbols.append(
            SymbolIR(
                kind=SymbolKind.METHOD if is_method else SymbolKind.FUNCTION,
                name=written.split("::")[-1],
                qualified_name=qname,
                span=_span(node),
                signature=signature.strip(),
                parent_qualified_name="::".join(scope) or None,
                is_definition=is_definition,
            )
        )
        return qname

    def _on_call(self, node: Any, src: bytes, out: ParsedFile, enclosing_fn: str | None) -> None:
        fn = node.child_by_field_name("function")
        if fn is None:
            return
        receiver_hint: str | None = None
        if fn.type == "field_expression":
            arg = fn.child_by_field_name("argument")
            field = fn.child_by_field_name("field")
            if field is None:
                return
            receiver_hint = _text(src, arg) if arg is not None else None
            callee = _text(src, field)
        elif fn.type in _NAME_NODES:
            callee = _text(src, fn)
        else:
            return
        out.call_sites.append(
            CallSiteIR(
                callee_name=callee,
                enclosing_qualified_name=enclosing_fn,
                line=node.start_point[0] + 1,
                receiver_hint=receiver_hint,
                arg_count=self._argument_count(node),
            )
        )

    @staticmethod
    def _argument_count(call_node: Any) -> int:
        """Arguments written at a call site, or -1 when they cannot be counted.

        Named children of the argument list are the arguments; commas are
        anonymous, so nesting and templates take care of themselves. A macro
        that swallowed the argument list leaves no node, and -1 keeps that call
        from excluding any overload.
        """
        args = call_node.child_by_field_name("arguments")
        if args is None:
            return -1
        return len(args.named_children)

    def _collect_types(
        self, node: Any, src: bytes, out: ParsedFile, enclosing_fn: str | None
    ) -> None:
        """Record every type named inside this subtree.

        Called at the three places the walker already stops to look at a type -
        a declaration, a function's return type and parameters, and a base
        clause - rather than by walking the whole tree for `type_identifier`.
        The generic walk returns early from exactly those branches, so a node
        type case in `_visit` never fires for them; and scanning everything
        would collect the same names many times over from expression contexts
        where they are values, not types.
        """
        if node is None:
            return
        stack = [node]
        seen = 0
        while stack and seen < 400:          # a bound, not a limit anyone hits
            current = stack.pop()
            seen += 1
            if current.type in ("type_identifier", "qualified_identifier"):
                text = _text(src, current)
                if text:
                    out.references.append(
                        ReferenceIR(
                            name=text,
                            kind="type",
                            enclosing_qualified_name=enclosing_fn,
                            line=current.start_point[0] + 1,
                        )
                    )
                if current.type == "type_identifier":
                    continue
            stack.extend(current.named_children)

    def _on_variable(
        self, node: Any, src: bytes, out: ParsedFile, scope: list[str],
        enclosing_fn: str | None, is_member: bool,
    ) -> None:
        type_node = node.child_by_field_name("type")
        if type_node is None:
            return
        self._collect_types(type_node, src, out, enclosing_fn)
        type_name = _clean_type(_text(src, type_node))
        if not type_name:
            return

        # A member belongs to the class whose body we are inside; a local
        # belongs to the function. One declaration can name several variables
        # (`Foo *a, *b;`), so every declarator is walked.
        owner = "::".join(scope) if is_member else enclosing_fn
        for child in node.named_children:
            if child is type_node:
                continue
            name_node = self._declared_name(child)
            if name_node is None:
                continue
            out.variables.append(
                VariableIR(
                    name=_text(src, name_node),
                    type_name=type_name,
                    scope_qualified_name=owner or None,
                    is_member=is_member,
                    line=node.start_point[0] + 1,
                )
            )

    def _declared_name(self, node: Any) -> Any | None:
        """Unwrap `*p`, `&r`, `p[3]`, `p = x` down to the identifier."""
        seen = 0
        while node is not None and seen < 8:
            if node.type in ("identifier", "field_identifier"):
                return node
            if node.type in _DECLARATOR_WRAPPERS:
                node = self._inner_declarator(node)
                seen += 1
                continue
            return None
        return None

    @staticmethod
    def _describe_errors(root: Any, source: bytes) -> str:
        """Say how badly a file failed to parse, not merely that it did.

        Every real C++ file trips the grammar somewhere - an unknown macro is
        enough - so a boolean "has errors" marks almost the whole codebase and
        distinguishes nothing. What matters is proportion: a file that is 0.3%
        error regions has been read correctly apart from one macro, while one
        that is 90% has not been read at all and any answer citing it is
        guesswork.

        Both numbers go in the message so the UI and `redsquirrel doctor` can show
        them without a schema change.
        """
        regions: list[tuple[int, int, str]] = []

        def walk(node: Any) -> None:
            if node.type == "ERROR" or getattr(node, "is_missing", False):
                text = source[node.start_byte : node.end_byte].decode("utf-8", "replace")
                regions.append((node.start_point[0] + 1, node.end_point[0] + 1, text))
                return  # the whole region is accounted for; do not descend
            for child in node.children:
                walk(child)

        walk(root)
        if not regions:
            return "file contains syntax errors; symbols may be partial"

        total_lines = max(root.end_point[0] + 1, 1)
        covered = sum(end - start + 1 for start, end, _ in regions)
        share = 100.0 * covered / total_lines

        first = regions[0][2].strip().split(None, 1)[0][:32] if regions[0][2].strip() else "?"
        verdict = "largely unparsed" if share >= 50.0 else "symbols may be partial"
        return (
            f"{len(regions)} unparsed region(s) covering {share:.1f}% of lines "
            f"(first starts at line {regions[0][0]} near {first!r}); {verdict}"
        )

    # ---------------------------------------------------------------- helpers
    def _find_function_declarator(self, node: Any) -> Any | None:
        declarator = node.child_by_field_name("declarator")
        seen = 0
        while declarator is not None and seen < 8:
            if declarator.type == "function_declarator":
                return declarator
            if declarator.type in _DECLARATOR_WRAPPERS:
                declarator = self._inner_declarator(declarator)
                seen += 1
                continue
            return None
        return None

    def _declarator_name(self, declarator: Any) -> Any | None:
        inner = declarator.child_by_field_name("declarator")
        seen = 0
        while inner is not None and seen < 8:
            if inner.type in _NAME_NODES:
                return inner
            inner = self._inner_declarator(inner)
            seen += 1
        return None

    @staticmethod
    def _inner_declarator(node: Any) -> Any | None:
        """Return the wrapped declarator across tree-sitter grammar variants.

        Most pointer/reference nodes expose a ``declarator`` field, but the C++
        grammar emits the child of a return-type reference declarator without
        that field name (``T& make()``). It is still the sole named child.
        """
        inner = node.child_by_field_name("declarator")
        if inner is not None:
            return inner
        named = node.named_children
        return named[0] if len(named) == 1 else None


register_parser(BACKEND_NAME, TreeSitterCppParser)
