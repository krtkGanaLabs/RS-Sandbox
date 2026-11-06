"""Deterministic, zero-LLM AST skeletonization for one supervisor subtask."""

from __future__ import annotations

import re
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

from redsquirrel.config import RetrievalSettings
from redsquirrel.domain.ids import RepoId
from redsquirrel.domain.models import Symbol
from redsquirrel.retrieval.graph_expand import GraphExpander
from redsquirrel.retrieval.search import CodeSearch
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao


@dataclass(slots=True)
class PrunedAstContext:
    text: str = ""
    target_symbols: list[str] = field(default_factory=list)
    citations: list[dict] = field(default_factory=list)
    provenance: list[dict] = field(default_factory=list)
    graph_facts: list[str] = field(default_factory=list)
    degraded_reasons: list[str] = field(default_factory=list)
    token_estimate: int = 0

    def to_state(self) -> dict:
        return {
            "text": self.text,
            "target_symbols": self.target_symbols,
            "citations": self.citations,
            "provenance": self.provenance,
            "graph_facts": self.graph_facts,
            "degraded_reasons": self.degraded_reasons,
            "token_estimate": self.token_estimate,
        }


# "What is this repo about", "explain the architecture", "what does this project
# do" - questions with no target symbol, which the symbol-first path answers
# badly: it falls through to `main`, hands the worker one function body, and the
# worker correctly reports that it cannot summarise a codebase from that. The
# fix is not a better prompt, it is different context.
_OVERVIEW_RE = re.compile(
    r"\b(?:what\s+(?:is|does)\s+(?:this|the)\s+(?:repo|repository|project|codebase|code\s*base)"
    r"|explain\s+(?:this|the)?\s*(?:repo|repository|project|codebase|architecture|structure|layout)"
    r"|(?:repo|repository|project|codebase)\s+overview"
    r"|high[- ]level\s+(?:overview|architecture|structure)"
    r"|how\s+is\s+(?:this|the)\s+(?:repo|repository|project|codebase)\s+(?:organis|organiz|structur)"
    r"|what\s+(?:is|are)\s+the\s+main\s+(?:parts|components|modules))",
    re.IGNORECASE,
)


def is_overview_query(query: str) -> bool:
    return bool(_OVERVIEW_RE.search(query or ""))


# "How do I build this in Visual Studio", "what are the prerequisites", "how do
# I run the tests". These have no target symbol either, and worse: the evidence
# that answers them - CMakeLists.txt, a .sln, a README - is not in the index at
# all, because index.include_globs covers C and C++ sources only. So the symbol
# path cannot help, and neither can the repository overview.
_HOWTO_RE = re.compile(
    r"\b(?:how\s+(?:do\s+i|to|would\s+i|can\s+i)\s+"
    r"(?:build|compile|run|debug|test|open|configure|install|set\s*up|analyse|analyze)"
    r"|how\s+is\s+(?:this|it)\s+built"
    r"|(?:build|compile|run|debug)\s+(?:this|it|the\s+project|instructions|steps)"
    r"|visual\s*studio|msvc|vcxproj|\.sln\b|cmake|makefile|meson|ninja"
    r"|prerequisite|dependencies\s+(?:to|for)\s+build|toolchain|compiler\s+version"
    r"|getting\s+started|quick\s*start)",
    re.IGNORECASE,
)


# What a build/run instruction looks like, so prose lines inside a fenced block
# are not mistaken for commands.
_COMMAND_RE = re.compile(
    r"^(?:cmake|msbuild|devenv|ninja|make|nmake|cl|g\+\+|clang\+\+|ctest|"
    r"pip|python|py|conda|poetry|uv|"
    r"git|vcpkg|conan|"
    r"redsquirrel|ollama|npm|bun|node|"
    r"cd|mkdir|set|export|\.\\|\./)\b",
    re.IGNORECASE,
)


def is_howto_query(query: str) -> bool:
    return bool(_HOWTO_RE.search(query or ""))


# "What calls X", "who uses X", "what breaks if I change X". These have a target
# symbol, so the symbol path already fires - but the evidence that answers them
# is the reference table and the call graph, not the body of the symbol itself.
# Reading a function tells you what it calls; it cannot tell you who calls it.
_RELATIONS_RE = re.compile(
    r"\b(?:who|what)\s+(?:else\s+)?(?:calls?|uses?|invokes?|references?|depends"
    r"|implements?|overrides?|inherits)"
    r"|\bcall(?:ers?|ees?|\s+sites?|\s+hierarchy)\b"
    r"|\bused\s+(?:by|from|where)\b|\breferences?\s+to\b"
    r"|\b(?:impact|effect|consequences?)\s+of\s+(?:changing|modifying|removing|renaming)"
    r"|\bwhat\s+(?:breaks|would\s+break)\b"
    r"|\bsafe\s+to\s+(?:remove|delete|rename|change)\b",
    re.IGNORECASE,
)


def is_relations_query(query: str) -> bool:
    return bool(_RELATIONS_RE.search(query or ""))


class AstPruner:
    """Keep target bodies and reduce dependencies to declarations.

    The supervisor supplies names or search terms, never source. This service
    resolves those names against SQLite and reads only the bounded ranges that
    the worker needs.
    """

    def __init__(
        self,
        files: FileDao,
        symbols: SymbolDao,
        search: CodeSearch,
        expander: GraphExpander,
        settings: RetrievalSettings,
        tokenize: Callable[[str], list[int]],
        profiles: object | None = None,
        docs: object | None = None,
        references: object | None = None,
    ) -> None:
        # Optional so every existing construction site and test keeps working;
        # when absent the pruner recomputes the same sections live, which is
        # what it did before the profile existed.
        self.profiles = profiles
        self.files = files
        self.symbols = symbols
        self.search = search
        self.expander = expander
        self.settings = settings
        self.tokenize = tokenize
        self.docs = docs
        self.references = references

    def prune(
        self,
        repo_id: RepoId,
        root: Path,
        query: str,
        requested_symbols: list[str],
        pinned_paths: list[str] | None = None,
        original_query: str = "",
        context_kind: str = "",
    ) -> PrunedAstContext:
        # Classify on what the USER asked, not only on the planner's rewrite.
        #
        # The supervisor decomposes a question into subtasks and hands each one
        # here as `query`. "How do I build this?" becomes "Identify the main code
        # file" - which is a reasonable decomposition and matches no procedural
        # pattern at all, so the build path never engaged and the answer came
        # back citing main.cpp. The question is the thing that says what kind of
        # evidence is wanted; the subtask says what to do with it, and only the
        # first can be classified.
        asked = original_query or query
        # The planner's decision, which sees the question before it is rewritten
        # into a subtask, OR-ed with the patterns, which see it after. The union
        # is deliberate: either party may ADD evidence, neither may remove it,
        # so a wrong classification from a 1.5b model costs tokens rather than
        # an answer. The regexes remain a floor, not the decision.
        kind = (context_kind or "").strip().lower()
        overview_query = (
            kind == "overview" or is_overview_query(asked) or is_overview_query(query))
        howto_query = (
            kind == "build" or is_howto_query(asked) or is_howto_query(query))
        docs_query = kind == "docs"
        relations_query = (
            kind == "relations" or is_relations_query(asked) or is_relations_query(query))
        targets = self._targets(repo_id, query, requested_symbols, pinned_paths or [])
        if relations_query and not targets and asked != query:
            # "What breaks if I change Scheduler::tick?" decomposes into a
            # subtask that no longer names the symbol. A relationship question
            # without its symbol has nothing to look up, so fall back to the
            # string that still contains it - the one the user typed.
            targets = self._targets(repo_id, asked, requested_symbols, pinned_paths or [])
        if (overview_query or howto_query or docs_query) and not relations_query \
                and not requested_symbols:
            # A repository question gets the repository, not the first four
            # symbols whose names happened to match a word in it.
            targets = []
        out = PrunedAstContext(target_symbols=[s.qualified_name for s in targets])
        sections: list[str] = []
        used = 0

        # Prefer the stored profile: it was built at index time from the same
        # inputs, it is cheaper, and two identical questions get identical
        # context - which live recomputation could not promise.
        # Read unconditionally. Three consecutive failures on "how do I build
        # this" all reduced to the same shape: the evidence existed, but a
        # regex decided the question did not deserve it. A classifier that has
        # to be right for the answer to be grounded is a classifier that will
        # keep being wrong; a bounded header the worker always sees is not.
        stored = self._profile_sections(repo_id)

        if howto_query:
            build = "\n\n".join(
                part for part in (stored.get("build"), stored.get("docs")) if part
            ) or self._build_context(root)
            if build:
                sections.append(build)
                out.provenance.append({"rel_path": "(build files)", "source": "build"})
                used += self._count(build)
            else:
                # Say it in the CONTEXT, not only in a degraded_reason the model
                # never sees. Absence of evidence is itself the answer to "how do
                # I build this" - and stated plainly it produces "this repository
                # documents no build system", which is true and useful, instead
                # of the model reasoning from whatever source files it was given.
                sections.append(
                    "## Build evidence\n"
                    "No build system files (CMakeLists.txt, *.sln, Makefile, meson.build) "
                    "and no build documentation were found in this repository, at the root "
                    "or two levels below it. State that plainly: the repository does not "
                    "document how it is built. Do not infer build steps from source files."
                )
                out.degraded_reasons.append(
                    "no build system files or build documentation found")

        if overview_query:
            overview = "\n\n".join(
                part for part in (stored.get("structure"), stored.get("types"),
                                  stored.get("entrypoints"), stored.get("docs"))
                if part
            ) or self._repo_overview(repo_id, root)
            if overview:
                sections.append(overview)
                out.provenance.append({"rel_path": "(repository index)", "source": "overview"})
                used += self._count(overview)

        for symbol in targets:
            rendered = self._body(root, symbol)
            if not rendered:
                continue
            cost = self._count(rendered)
            if used + cost > self.settings.target_body_token_budget:
                out.degraded_reasons.append("target body budget reached")
                break
            sections.append(rendered)
            used += cost
            source_file = self.files.get(symbol.file_id)
            if source_file:
                pinned = {path.casefold() for path in (pinned_paths or [])}
                cite = {
                    "rel_path": source_file.rel_path,
                    "start_line": symbol.start_line,
                    "end_line": symbol.end_line,
                    "symbol_name": symbol.qualified_name,
                    "source": (
                        "pinned"
                        if source_file.rel_path.casefold() in pinned
                        else "automatic_target"
                    ),
                }
                out.citations.append(cite)
                out.provenance.append(cite)

        expansion = self.expander.around_symbols(repo_id, out.target_symbols)
        out.graph_facts = [fact.render() for fact in expansion.facts]
        dependency_lines: list[str] = []
        seen: set[str] = set(out.target_symbols)
        for qname in expansion.neighbour_qnames:
            if qname in seen or len(dependency_lines) >= self.settings.dependency_signature_limit:
                continue
            seen.add(qname)
            found = self.symbols.by_qualified_name(repo_id, qname)
            if not found:
                continue
            symbol = found[0]
            source_file = self.files.get(symbol.file_id)
            signature = symbol.signature or f"{symbol.kind.value} {symbol.qualified_name}"
            location = source_file.rel_path if source_file else "unknown"
            dependency_lines.append(f"- {signature}  // {location}:{symbol.start_line}")

        if dependency_lines:
            sections.append("## Dependency signatures\n" + "\n".join(dependency_lines))
        if out.graph_facts:
            sections.append("## Graph facts\n" + "\n".join(f"- {f}" for f in out.graph_facts))

        literal_hits = self._literal_hits(repo_id, root, query)
        if literal_hits:
            sections.append("## Literal/configuration matches\n" + "\n".join(
                f"- {hit.rel_path}:{hit.line}: {hit.text}" for hit in literal_hits
            ))
            for hit in literal_hits:
                provenance = {
                    "rel_path": hit.rel_path,
                    "start_line": hit.line,
                    "end_line": hit.line,
                    "source": "automatic_text",
                }
                out.provenance.append(provenance)
                out.citations.append(provenance)

        if not targets and not overview_query and not howto_query and not docs_query:
            overview = self._project_overview(root)
            if overview:
                sections.append(overview)
                out.provenance.append({"rel_path": "CMakeLists.txt/README.md", "source": "overview"})
            out.degraded_reasons.append("no exact target symbol; used bounded project overview")

        doc_hits = self._document_hits(repo_id, asked, query)
        if doc_hits:
            rendered = []
            for hit in doc_hits:
                rendered.append(
                    f"### {hit.rel_path}:{hit.start_line}-{hit.end_line} - {hit.heading}\n"
                    f"{hit.body.strip()[:900]}")
                cite = {
                    "rel_path": hit.rel_path, "start_line": hit.start_line,
                    "end_line": hit.end_line, "symbol_name": hit.heading,
                    "source": "document",
                }
                out.citations.append(cite)
                out.provenance.append(cite)
            text = "## Documentation\n" + "\n\n".join(rendered)
            sections.append(text)
            used += self._count(text)

        if relations_query and out.target_symbols:
            relations, cites = self._relations_section(repo_id, out.target_symbols)
            if relations:
                sections.append(relations)
                used += self._count(relations)
                out.citations.extend(cites)
                out.provenance.extend(cites)
            else:
                out.degraded_reasons.append(
                    "no resolved references or call edges for the target symbol")

        if not stored:
            # Loud, because it is silently recoverable and invisible otherwise:
            # a repository indexed before the profile existed answers every
            # repository-level question from source files and looks merely
            # unhelpful rather than un-indexed.
            out.degraded_reasons.append(
                "no repository profile stored; re-run `redsquirrel index <path>` to build it")

        if not overview_query and not howto_query:
            facts = self._profile_header(stored)
            if facts:
                sections.insert(0, facts)
                out.provenance.append(
                    {"rel_path": "(repository profile)", "source": "profile"})

        out.text = "\n\n".join(sections)
        out.token_estimate = self._count(out.text) if out.text else 0
        return out

    def _count(self, text: str) -> int:
        return len(self.tokenize(text))

    def _literal_hits(self, repo_id: RepoId, root: Path, query: str):  # type: ignore[no-untyped-def]
        quoted = re.findall(r"['\"]([^'\"]{3,80})['\"]", query)
        distinctive = re.findall(r"\b[A-Za-z_][A-Za-z0-9_-]*(?:-[A-Za-z0-9_-]+)+\b", query)
        keywords = re.findall(
            r"\b(?:import|export|module|#define|constexpr)\b", query, re.IGNORECASE
        )
        needles = list(dict.fromkeys([*quoted, *distinctive, *keywords]))[:3]
        hits = []
        for needle in needles:
            hits.extend(self.search.text(repo_id, root, needle, limit=8 - len(hits)))
            if len(hits) >= 8:
                break
        return hits

    def _targets(
        self, repo_id: RepoId, query: str, requested: list[str], pinned_paths: list[str]
    ) -> list[Symbol]:
        targets: list[Symbol] = []
        seen: set[str] = set()

        def add(symbol: Symbol) -> None:
            if symbol.id not in seen and len(targets) < 4:
                seen.add(symbol.id)
                targets.append(symbol)

        for name in requested:
            for symbol in self.search.exact_symbol(repo_id, name):
                add(symbol)
        if not targets:
            for symbol, _score in self.search.symbols_matching(repo_id, query, limit=4):
                add(symbol)
        if len(targets) < 2:
            words = re.findall(r"[A-Za-z][A-Za-z0-9_]+", query)
            stems: list[str] = []
            for word in words:
                lower = word.lower()
                for suffix in ("ing", "ied", "ed", "es", "s"):
                    if lower.endswith(suffix) and len(lower) - len(suffix) >= 4:
                        lower = lower[:-len(suffix)] + ("y" if suffix == "ied" else "")
                        break
                if len(lower) >= 4:
                    stems.append(lower)
            for term in dict.fromkeys(stems):
                for symbol, _score in self.search.symbols_matching(repo_id, term, limit=2):
                    add(symbol)
        if not targets:
            for name in ("main", "wmain", "WinMain"):
                for symbol in self.search.exact_symbol(repo_id, name):
                    add(symbol)
        for rel_path in pinned_paths[:3]:
            source_file = self.files.get_by_path(repo_id, rel_path)
            if source_file:
                for symbol in self.symbols.for_file(source_file.id)[:2]:
                    add(symbol)
        return targets

    def _body(self, root: Path, symbol: Symbol) -> str:
        source_file = self.files.get(symbol.file_id)
        if not source_file:
            return ""
        try:
            lines = (root / source_file.rel_path).read_text(
                encoding="utf-8", errors="replace"
            ).splitlines()
        except OSError:
            return ""
        start = max(1, symbol.start_line)
        end = min(len(lines), max(start, symbol.end_line))
        body = "\n".join(f"{line_no:6d} | {lines[line_no - 1]}" for line_no in range(start, end + 1))
        fence = "cpp"
        if symbol.kind.value == "section" or source_file.rel_path.lower().endswith(
                (".md", ".markdown", ".rst", ".txt", ".adoc")):
            fence = "text"
        return (f"## Target {symbol.qualified_name}\n"
                f"### {source_file.rel_path}:{start}-{end}\n"
                f"```{fence}\n{body}\n```")

    def _relations_section(
        self, repo_id: RepoId, qnames: list[str]
    ) -> tuple[str, list[dict]]:
        """Who calls this symbol, at what line, and how sure the resolver is.

        This is the half of the tool that does not guess. The resolver already
        produced these rows with a confidence and the rule that produced it, and
        until now the model answering "what calls X" could not see any of them -
        it read the body of X and inferred. Reading a function tells you what it
        calls; only the index can tell you who calls it.

        Both confidence bands are shown, labelled. Presenting an inferred edge
        as certain is how a tool like this loses trust the first time somebody
        checks it, and hiding the uncertain ones is the same failure quietly.
        """
        if self.references is None:
            return "", []
        blocks: list[str] = []
        citations: list[dict] = []
        for qname in qnames[:2]:
            try:
                counts = self.references.count_for(repo_id, qname)
                rows = self.references.find(repo_id, qname, limit=12)
            except Exception:                        # table absent mid-migration
                continue
            hierarchy = self.expander.hierarchy(repo_id, qname, incoming=True, limit=8)
            if not rows and not hierarchy:
                continue

            certain = [r for r in rows if float(r.get("confidence") or 0) >= 0.7][:8]
            possible = [r for r in rows if float(r.get("confidence") or 0) < 0.7][:4]
            total = sum(counts.values()) or len(rows)
            lines = [
                f"## References to {qname}",
                f"{total} recorded reference(s): "
                + ", ".join(f"{n} {kind}" for kind, n in sorted(counts.items()))
                + f". Showing {len(certain)} certain and {len(possible)} possible.",
            ]

            def render(row: dict) -> str:
                where = f"{row.get('rel_path')}:{row.get('line')}"
                enclosing = row.get("enclosing") or "file scope"
                return (f"- {where}  {row.get('kind')} in {enclosing}  "
                        f"(confidence {float(row.get('confidence') or 0):.2f}, "
                        f"{row.get('resolution')})")

            for group, label in ((certain, "certain"), (possible, "possible")):
                if not group:
                    continue
                if label == "possible":
                    lines.append("Lower confidence - the resolver could not fully "
                                 "qualify these; verify before relying on them:")
                for row in group:
                    lines.append(render(row))
                    citations.append({
                        "rel_path": row.get("rel_path"), "start_line": row.get("line"),
                        "end_line": row.get("line"), "symbol_name": qname,
                        "source": f"reference_{label}",
                    })

            if hierarchy:
                lines.append("Transitive callers (distance from the symbol):")
                for row in hierarchy[:8]:
                    lines.append(
                        f"- {row.get('qualified_name')}  "
                        f"{row.get('rel_path')}  depth {row.get('distance')}")
            blocks.append("\n".join(lines))
        return "\n\n".join(blocks), citations

    def _document_hits(self, repo_id: RepoId, asked: str, query: str) -> list:
        """Prose from the repository's own documents, ranked by FTS.

        Both strings are searched because they fail in opposite directions: the
        user's question carries the vocabulary the documents use ("build",
        "prerequisites"), and the planner's subtask carries the symbol names
        that a design note discusses by name. Neither alone finds both.
        """
        if self.docs is None:
            return []
        seen: set[tuple[str, int]] = set()
        hits = []
        for text in (asked, query):
            if not text.strip():
                continue
            for hit in self.docs.search(repo_id, text, limit=3):
                key = (hit.rel_path, hit.start_line)
                if key in seen or not hit.body.strip():
                    continue
                seen.add(key)
                hits.append(hit)
                if len(hits) >= 4:
                    return hits
        return hits

    def _profile_header(self, stored: dict[str, str]) -> str:
        """A bounded standing brief: what this repository is and how it builds.

        Small on purpose - roughly 400 tokens against a 4096 context - so it
        costs the symbol path almost nothing while removing the case where a
        procedural question is decomposed into a subtask that reads like a
        symbol lookup and the build evidence is never fetched at all.
        """
        parts: list[str] = []
        for name, keep in (("structure", 8), ("build", 12)):
            body = (stored.get(name) or "").strip()
            if not body:
                continue
            lines = [line for line in body.splitlines() if line.strip()][:keep]
            parts.append("\n".join(lines))
        if not parts:
            return ""
        text = "\n".join(parts)
        if len(text) > 1200:
            text = text[:1200].rsplit("\n", 1)[0]
        return "## Repository facts (from the indexed profile)\n" + text

    def _profile_sections(self, repo_id: RepoId) -> dict[str, str]:
        """The stored profile, or nothing if it has not been built yet.

        A repository indexed before the profile existed has none, and an index
        that failed its profile step has none; both must fall back to live
        computation rather than answering with an empty overview.
        """
        if self.profiles is None:
            return {}
        try:
            return {name: body for name, body in self.profiles.sections(repo_id).items() if body}
        except Exception:                                  # a missing table, mid-migration
            return {}

    def _build_context(self, root: Path) -> str:
        """How this repository is built, read off the build files themselves.

        The point is grounding, not instruction. A model asked "how do I build
        this in Visual Studio" will happily produce a plausible generic answer;
        what makes the answer trustworthy is that it names THIS project's
        generator, targets, standard and prerequisites, taken from the files on
        disk. Everything below is quoted or extracted, never inferred.
        """
        sections: list[str] = []
        found: list[str] = []

        # Which build systems are present. This alone changes the answer
        # completely - an .sln means "open it", a bare CMakeLists means
        # "configure a generator first".
        # Three levels, not one. A C++ repository routinely keeps its build files
        # a subdirectory or two down - ui/imgui/CMakeLists.txt, build/x.sln - and
        # a root-only probe reports "no build system" for a project that plainly
        # has one. Bounded depth and a result cap keep it from walking a whole
        # tree; build output directories are skipped because a generated .sln
        # under build/ is an artefact, not an instruction.
        probes = (
            ("CMake", ["CMakeLists.txt"]),
            ("Visual Studio solution", ["*.sln"]),
            ("Visual Studio project", ["*.vcxproj"]),
            ("Make", ["Makefile", "GNUmakefile"]),
            ("Meson", ["meson.build"]),
            ("Bazel", ["BUILD.bazel", "WORKSPACE"]),
            ("vcpkg manifest", ["vcpkg.json"]),
            ("Conan", ["conanfile.txt", "conanfile.py"]),
            ("CMake presets", ["CMakePresets.json"]),
        )
        skip = {"build", "out", "_build", "cmake-build-debug", "cmake-build-release",
                ".git", ".vs", "node_modules", "third_party", "vendor", "external"}

        def find(name: str) -> list[Path]:
            results: list[Path] = []
            for depth in ("", "*/", "*/*/"):
                try:
                    for path in sorted(root.glob(depth + name)):
                        if any(part in skip for part in path.relative_to(root).parts[:-1]):
                            continue
                        results.append(path)
                        if len(results) >= 4:
                            return results
                except OSError:
                    continue
            return results

        hits: dict[str, list[Path]] = {}
        for label, patterns in probes:
            paths: list[Path] = []
            for pattern in patterns:
                paths.extend(find(pattern))
            if paths:
                hits[label] = paths[:4]
                found.append(f"- {label}: " + ", ".join(
                    str(path.relative_to(root)) for path in paths[:4]))
        if not found:
            return ""
        sections.append("## Build systems present\n" + "\n".join(found))

        # What CMake declares. Targets and the language standard are the two
        # facts that decide what someone actually types.
        for path in hits.get("CMake", [])[:2]:
            try:
                text = path.read_text(encoding="utf-8", errors="replace")[:20000]
            except OSError:
                continue
            facts: list[str] = []
            for label, pattern in (
                ("project", r"project\s*\(\s*([^\s\)]+)"),
                ("minimum CMake", r"cmake_minimum_required\s*\(\s*VERSION\s+([0-9.]+)"),
                ("C++ standard", r"CMAKE_CXX_STANDARD\s+(\d+)"),
            ):
                match = re.search(pattern, text, re.IGNORECASE)
                if match:
                    facts.append(f"- {label}: {match.group(1)}")
            for label, pattern in (
                ("executable", r"add_executable\s*\(\s*([A-Za-z0-9_\-]+)"),
                ("library", r"add_library\s*\(\s*([A-Za-z0-9_\-]+)"),
                ("find_package", r"find_package\s*\(\s*([A-Za-z0-9_\-]+)"),
            ):
                names = list(dict.fromkeys(re.findall(pattern, text, re.IGNORECASE)))[:8]
                if names:
                    facts.append(f"- {label}: " + ", ".join(names))
            if facts:
                sections.append(f"### {path.relative_to(root)} declares\n" + "\n".join(facts))

        # The commands, extracted - not the documents, quoted.
        #
        # Handing the model three thousand characters of prose gets you "see
        # QUICKSTART.md", because that is what the prose says. Somebody asking
        # how to build wants the lines they can paste. So the fenced blocks and
        # command-shaped lines are pulled out and presented AS commands, tagged
        # with the file they came from so the answer stays checkable.
        commands: list[str] = []
        prose: list[str] = []
        doc_names = ("QUICKSTART.md", "BUILD.md", "BUILDING.md", "INSTALL.md",
                     "README.md", "CONTRIBUTING.md", "docs/BUILD.md",
                     "docs/BUILDING.md", "docs/INSTALL.md")
        for name in doc_names:
            path = root / name
            if not path.is_file():
                continue
            try:
                text = path.read_text(encoding="utf-8", errors="replace")[:12000]
            except OSError:
                continue

            # Inline code spans as well as fenced blocks. Plenty of READMEs
            # document their commands in a table of `backticked` cells, and an
            # extractor that only understands fences reports "no commands found"
            # for a file whose whole purpose is listing them.
            for span in re.findall(r"`([^`\n]{4,120})`", text):
                line = span.strip().lstrip("$> ").removeprefix("PS ").strip()
                if _COMMAND_RE.match(line) and f"{line}    # {name}" not in commands:
                    commands.append(f"{line}    # {name}")
                if len(commands) >= 28:
                    break

            for block in re.findall(r"```[a-zA-Z0-9_+-]*\s*\n(.*?)```", text, re.DOTALL):
                for raw in block.splitlines():
                    line = raw.strip()
                    if not line or line.startswith("#") or line.startswith("//"):
                        continue
                    if line.startswith(("$", ">", "PS ")):
                        line = line.lstrip("$> ").removeprefix("PS ").strip()
                    if _COMMAND_RE.match(line) and line not in commands:
                        commands.append(f"{line}    # {name}")
                    if len(commands) >= 28:
                        break
                if len(commands) >= 28:
                    break

            # A little prose for the parts a command list cannot carry - version
            # requirements, "run this from the repository root", caveats.
            head = "\n".join(
                para for para in text.split("\n\n")[:6]
                if not para.lstrip().startswith("```")
            )[:900]
            if head.strip():
                prose.append(f"### {name} (excerpt)\n{head}")
            if len(commands) >= 28:
                break

        if commands:
            sections.append(
                "## Commands documented in this repository\n"
                "These are quoted verbatim from the files named beside them. Give the "
                "user these steps directly; do not tell them to open the file.\n"
                + "\n".join(f"    {command}" for command in commands)
            )
        sections.extend(prose[:3])

        return "\n\n".join(sections)

    def _repo_overview(self, repo_id: RepoId, root: Path) -> str:
        """What the repository IS, assembled from the index.

        Deliberately structural rather than lexical: counts, the directory shape,
        and the declared types. That is what somebody asking "what is this?"
        actually wants, and every line of it is a fact the indexer recorded
        rather than something the model inferred from one file it happened to be
        shown.
        """
        sections: list[str] = []
        files = self.files.list(repo_id, limit=4000)
        if not files:
            return ""

        # Shape: which top-level directories hold the code, and how much.
        buckets: dict[str, int] = {}
        for source in files:
            head = source.rel_path.replace("\\", "/").split("/", 1)
            key = head[0] if len(head) > 1 else "(root)"
            buckets[key] = buckets.get(key, 0) + 1
        shape = sorted(buckets.items(), key=lambda kv: kv[1], reverse=True)[:12]
        sections.append(
            "## Repository shape\n"
            + f"- {len(files)} indexed source file(s)\n"
            + "\n".join(f"- {name}/  {count} file(s)" for name, count in shape)
        )

        # The declared types, which is the closest thing to a table of contents a
        # C++ codebase has. Capped, and named with their file so the worker can
        # cite them.
        types: list[str] = []
        for source in files:
            if len(types) >= self.settings.overview_symbol_limit:
                break
            for symbol in self.symbols.for_file(source.id):
                if symbol.kind.value in ("class", "struct", "module"):
                    types.append(f"- {symbol.qualified_name}  // {source.rel_path}:{symbol.start_line}")
                    if len(types) >= self.settings.overview_symbol_limit:
                        break
        if types:
            sections.append("## Declared types\n" + "\n".join(types))

        # Entry points, when there are any: a program and a library read very
        # differently and this is the cheapest way to tell them apart.
        entries: list[str] = []
        for name in ("main", "wmain", "WinMain", "DllMain"):
            for symbol in self.search.exact_symbol(repo_id, name):
                source = self.files.get(symbol.file_id)
                entries.append(f"- {symbol.qualified_name}  // "
                               f"{source.rel_path if source else '?'}:{symbol.start_line}")
        if entries:
            sections.append("## Entry points\n" + "\n".join(entries))

        prose = self._project_overview(root)
        if prose:
            sections.append(prose)
        return "\n\n".join(sections)

    @staticmethod
    def _project_overview(root: Path) -> str:
        parts: list[str] = []
        for name in ("README.md", "CMakeLists.txt"):
            path = root / name
            if not path.is_file():
                continue
            try:
                text = path.read_text(encoding="utf-8", errors="replace")[:4000]
            except OSError:
                continue
            parts.append(f"### {name}\n{text}")
        return "## Project overview\n" + "\n\n".join(parts) if parts else ""
