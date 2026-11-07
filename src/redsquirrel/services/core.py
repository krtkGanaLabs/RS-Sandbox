"""Transport-neutral facade for every supported Cairn use case."""

from __future__ import annotations

import dataclasses
import os

from collections.abc import Callable
from importlib import resources
from pathlib import Path
from typing import Any

from redsquirrel.config import Settings
from redsquirrel.domain.ids import ConversationId, ProposalId, RepoId
from redsquirrel.errors import (
    ConversationNotFound,
    ProposalNotFound,
    TraceNotFound,
    UnknownGraphQuery,
)
from redsquirrel.graph.base import QUERY_NAMES
from redsquirrel.llm.base import CancelToken
from redsquirrel.services.container import Container
from redsquirrel.services.dto import (
    AskRequest,
    AskResponse,
    FileContent,
    FileEntry,
    GraphQueryRequest,
    HealthResponse,
    IndexRequest,
    NewConversation,
    OpenRepoRequest,
    PinRequest,
    RepoSummary,
    ResumeRequest,
)

EventCallback = Callable[[dict[str, Any]], None]


class CairnCore:
    """The sole public entry point into Cairn's application services."""

    def __init__(
        self, container: Container | None = None, settings: Settings | None = None
    ) -> None:
        if container is not None and settings is not None:
            raise ValueError("pass either container or settings, not both")
        self._container = container or Container(settings)

    def close(self) -> None:
        self._container.close()

    def runtime_info(self) -> dict[str, str]:
        return {
            "data_dir": str(self._container.settings.data_dir),
            "db_path": str(self._container.settings.db_path),
        }

    def open_repository(self, request: OpenRepoRequest) -> RepoSummary:
        repo = self._container.repository_service.open(request.root_path, request.name)
        return RepoSummary(**self._container.repository_service.summary(repo.id))

    def repositories(self) -> list[RepoSummary]:
        return [
            RepoSummary(**self._container.repository_service.summary(repo.id))
            for repo in self._container.repository_service.list()
        ]

    def repository(self, repo_id: str) -> RepoSummary:
        return RepoSummary(**self._container.repository_service.summary(RepoId(repo_id)))

    def index(self, repo_id: str, request: IndexRequest) -> dict[str, Any]:
        self._container.indexing_service.start(
            RepoId(repo_id), full=request.full, max_files=request.max_files
        )
        return {"started": True, "repo_id": repo_id}

    def index_status(self, repo_id: str) -> dict[str, Any]:
        return self._container.indexing_service.status(RepoId(repo_id))

    def retrieve(
        self, repo_id: str, query: str, limit: int = 15, include_graph: bool = True
    ) -> dict[str, Any]:
        from redsquirrel.domain.retrieval import GraphFact
        from redsquirrel.retrieval.context_builder import RetrievalInput, render_context

        rid = RepoId(repo_id)
        repo = self._container.repository_service.get(rid)
        hits = self._container.search.symbols_matching(rid, query, limit=limit)
        facts: list[GraphFact] = []
        graph_symbols = []
        graph_error = None
        seeds = [symbol.qualified_name for symbol, _score in hits[:4]]
        if seeds and include_graph:
            try:
                expansion = self._container.expander.around_symbols(rid, seeds)
                facts = expansion.facts
                for qualified_name in expansion.neighbour_qnames[:8]:
                    found = self._container.symbols.by_qualified_name(rid, qualified_name)
                    if found:
                        graph_symbols.append(found[0])
            except Exception as exc:
                graph_error = str(exc)
        bundle = self._container.context_builder.build(
            RetrievalInput(
                repo_id=rid,
                root=Path(repo.root_path),
                pinned_paths=[],
                symbol_hits=hits,
                graph_symbols=graph_symbols,
                facts=facts,
            )
        )
        return {
            "hits": [
                {
                    "score": score,
                    "kind": symbol.kind.value,
                    "qualified_name": symbol.qualified_name,
                    "rel_path": (
                        source.rel_path
                        if (source := self._container.files.get(symbol.file_id))
                        else None
                    ),
                    "start_line": symbol.start_line,
                    "end_line": symbol.end_line,
                }
                for symbol, score in hits
            ],
            "facts": [fact.render() for fact in facts],
            "context": render_context(bundle),
            "chunks": len(bundle.chunks),
            "fact_count": len(bundle.facts),
            "tokens": bundle.token_estimate,
            "token_budget": bundle.token_budget,
            "dropped_chunks": bundle.dropped_chunks,
            "graph_error": graph_error,
        }

    def propose_files(
        self, repo_id: str, rel_paths: list[str], instruction: str
    ) -> dict[str, Any]:
        from redsquirrel.changes.proposal_service import (
            extract_code_block,
            extract_labelled_blocks,
        )
        from redsquirrel.ingest.scanner import decode_source
        from redsquirrel.retrieval.slicer import safe_join

        rid = RepoId(repo_id)
        root = self._container.repository_service.root(rid)
        originals = {
            rel_path: decode_source(safe_join(root, rel_path).read_bytes())
            for rel_path in dict.fromkeys(rel_paths)
        }
        token_count = sum(len(self._container.llm.tokenize(text)) for text in originals.values())
        budget = self._container.settings.retrieval.context_token_budget
        if token_count > budget:
            return {
                "status": "too_large",
                "tokens": token_count,
                "token_budget": budget,
            }
        if len(originals) > 1:
            blocks = "\n\n".join(
                f"### {rel_path}\n```cpp\n{text}\n```"
                for rel_path, text in originals.items()
            )
            template = resources.files("redsquirrel.llm.prompts").joinpath(
                "propose_change_multi.md"
            ).read_text(encoding="utf-8")
            prompt = template.format(files=blocks, instruction=instruction)
        else:
            rel_path, original = next(iter(originals.items()))
            template = resources.files("redsquirrel.llm.prompts").joinpath(
                "propose_change.md"
            ).read_text(encoding="utf-8")
            prompt = template.format(
                rel_path=rel_path, original=original, instruction=instruction
            )
        completion = self._container.llm.generate(prompt)
        if len(originals) > 1:
            returned = extract_labelled_blocks(completion.text)
            proposed = {
                rel_path: returned[rel_path]
                for rel_path in originals
                if rel_path in returned
            }
        else:
            block = extract_code_block(completion.text)
            proposed = {} if block is None else {next(iter(originals)): block}
        if not proposed:
            return {"status": "declined", "answer": completion.text.strip()}
        conversation = self._container.chat_service.create_conversation(
            rid, instruction[:60]
        )
        proposal = self._container.proposal_service.create_many(
            repo_id=rid,
            conversation_id=conversation.id,
            root=root,
            proposed=proposed,
            summary=instruction,
            rationale=completion.text.split("```")[0].strip()[:2000],
        )
        return {"status": "proposed", **self.get_proposal(str(proposal.id))}

    def list_files(
        self, repo_id: str, prefix: str = "", limit: int = 2000
    ) -> list[FileEntry]:
        rows = self._container.repository_service.tree(RepoId(repo_id), prefix, limit)
        return [FileEntry(**row) for row in rows]

    def read_file(
        self, repo_id: str, rel_path: str, start_line: int = 1, end_line: int | None = None
    ) -> FileContent:
        from redsquirrel.agent.tools.repo_tools import read_file

        context = self._tool_context(repo_id)
        return FileContent(
            **read_file(
                context, rel_path=rel_path, start_line=start_line, end_line=end_line
            )
        )

    def solution(self, repo_id: str) -> dict[str, Any]:
        """Solutions, projects, filters and files as Visual Studio's Solution Explorer shows them."""
        from redsquirrel.ingest.solution import solution_view

        rid = RepoId(repo_id)
        indexed = {row["rel_path"] for row in self._container.repository_service.tree(rid, "", 1_000_000)}
        return solution_view(self._container.repository_service.root(rid), indexed)

    def view_file(self, repo_id: str, rel_path: str) -> dict[str, Any]:
        """A file for the code viewer: raw text, syntax spans per line (C/C++), and its outline."""
        from redsquirrel.ingest.highlight import highlight
        from redsquirrel.ingest.ignore import language_for

        root = self._container.repository_service.root(RepoId(repo_id)).resolve()
        path = (root / rel_path).resolve()
        if root not in path.parents:
            raise ValueError(f"{rel_path} is outside the repository")
        limit = 2 * 1024 * 1024
        data = path.read_bytes()
        text = data[:limit].decode("utf-8", errors="replace")
        language = str(getattr(language_for(path), "value", language_for(path)))
        spans = highlight(text) if language in ("c", "cpp", "cpp_header") else []
        try:
            outline = self.outline(repo_id, rel_path)
        except Exception:  # noqa: BLE001 - a file that is not indexed simply has no outline
            outline = []
        return {"rel_path": rel_path, "text": text, "truncated": len(data) > limit,
                "total_lines": text.count("\n") + 1, "language": language,
                "spans": [[list(span) for span in line] for line in spans], "outline": outline}

    def outline(self, repo_id: str, rel_path: str) -> list[dict[str, Any]]:
        from redsquirrel.agent.tools.repo_tools import file_outline

        return file_outline(self._tool_context(repo_id), rel_path=rel_path)

    def graph_queries(self) -> list[str]:
        return sorted(QUERY_NAMES)

    def run_graph_query(
        self, repo_id: str, request: GraphQueryRequest
    ) -> list[dict[str, Any]]:
        if request.name not in QUERY_NAMES:
            raise UnknownGraphQuery(f"unknown graph query {request.name!r}")
        return self._container.graph_queries.run(
            request.name, repo_id=RepoId(repo_id), **request.params
        )

    def graph_stats(self, repo_id: str) -> dict[str, Any]:
        return self._container.graph_queries.stats(RepoId(repo_id))

    def references(self, repo_id: str, symbol: str, limit: int = 200) -> dict[str, Any]:
        rid = RepoId(repo_id)
        rows = self._container.references.find(rid, symbol, limit=limit)
        floor = self._container.references.CERTAIN
        return {
            "symbol": symbol,
            "counts": self._container.references.count_for(rid, symbol),
            "certain": [
                row for row in rows if float(row.get("confidence") or 0) >= floor
            ],
            "possible": [
                row for row in rows if float(row.get("confidence") or 0) < floor
            ],
        }

    def symbol_suggestions(self, repo_id: str, name: str) -> list[str]:
        return [
            symbol.qualified_name
            for symbol in self._container.symbols.by_name(
                RepoId(repo_id), name.rsplit("::", 1)[-1]
            )[:8]
        ]

    def new_conversation(self, request: NewConversation) -> dict[str, Any]:
        conversation = self._container.chat_service.create_conversation(
            RepoId(request.repo_id), request.title
        )
        return {
            "id": conversation.id,
            "title": conversation.title,
            "repo_id": conversation.repo_id,
        }

    def conversations(self, repo_id: str) -> list[dict[str, Any]]:
        return [
            {
                "id": conversation.id,
                "title": conversation.title,
                "updated_at": conversation.updated_at.isoformat(),
                "archived": conversation.archived,
            }
            for conversation in self._container.chat.list_conversations(
                RepoId(repo_id), include_archived=True
            )
        ]

    def messages(self, conversation_id: str) -> list[dict[str, Any]]:
        return self._container.chat_service.messages(ConversationId(conversation_id))

    def ask(
        self,
        conversation_id: str,
        request: AskRequest,
        cancel: CancelToken | None = None,
    ) -> AskResponse:
        result = self._container.chat_service.ask(
            ConversationId(conversation_id), request.question, cancel, request.mode, request.model
        )
        return AskResponse(**result)

    def ask_stream(
        self,
        conversation_id: str,
        request: AskRequest,
        on_event: EventCallback,
        cancel: CancelToken | None = None,
    ) -> None:
        for event in self._container.chat_service.ask_stream(
            ConversationId(conversation_id), request.question, cancel, request.mode, request.model
        ):
            on_event(event)

    def resume(
        self, conversation_id: str, request: ResumeRequest, cancel: CancelToken | None = None
    ) -> AskResponse:
        result = self._container.chat_service.resume(
            ConversationId(conversation_id), request.decision, request.note, cancel
        )
        return AskResponse(**result)

    # ------------------------------------------------------------ MCP
    def mcp_tools(self, allow_proposals: bool = False) -> list[dict[str, Any]]:
        """The code tools offered to an outside agent: reading always, proposing only when allowed."""
        from redsquirrel.agent.tools.catalog import EDIT, READ, tools_for

        tiers = {READ, EDIT} if allow_proposals else {READ}
        return [{"name": spec.name, "description": spec.description, "inputSchema": spec.parameters}
                for spec in tools_for(tiers).values()]

    def call_tool(self, repo_id: str, name: str, arguments: dict[str, Any],
                  allow_proposals: bool = False) -> dict[str, Any]:
        """Run one catalog tool for an outside agent. Proposals land as drafts for review in RedSquirrel."""
        import json

        from redsquirrel.agent.tools.catalog import EDIT, READ, tools_for

        tools = tools_for({READ, EDIT} if allow_proposals else {READ})
        spec = tools.get(name)
        if spec is None:
            return {"text": f"unknown tool {name!r}; available: {sorted(tools)}", "failed": True}
        rid = RepoId(repo_id)
        repo = self._container.repository_service.get(rid)
        chat = self._container.chat_service
        ctx = chat._tool_context_factory(repo_id, Path(repo.root_path), None)
        if spec.tier == EDIT:
            ctx.proposals = self._container.proposal_service
            ctx.conversation_id = self._mcp_conversation(rid)
        try:
            raw = spec.fn(ctx, **arguments)
        except Exception as exc:  # noqa: BLE001 - reported to the outside agent, not raised
            return {"text": f"{name} failed: {exc}", "failed": True}
        text = raw if isinstance(raw, str) else json.dumps(raw, default=str, ensure_ascii=False)
        if len(text) > spec.max_result_chars:
            text = text[: spec.max_result_chars] + "\n... [truncated; narrow the request]"
        return {"text": text, "failed": False}

    def _mcp_conversation(self, repo_id: RepoId) -> str:
        """One conversation per repository collects what outside agents propose."""
        title = "Proposals from MCP"
        for conversation in self._container.chat.list_conversations(repo_id, include_archived=True):
            if conversation.title == title:
                return str(conversation.id)
        return str(self._container.chat_service.create_conversation(repo_id, title).id)

    def resolve_repository(self, id_or_path: str) -> str:
        """A repository id from an id or a root folder that RedSquirrel already knows."""
        wanted = Path(id_or_path).expanduser().resolve() if id_or_path else None
        for repo in self.repositories():
            if repo.id == id_or_path or (wanted is not None and Path(repo.root_path).resolve() == wanted):
                return repo.id
        raise ValueError(f"unknown repository {id_or_path!r}; open and index it in RedSquirrel first")

    def git_status(self, repo_id: str) -> dict[str, Any]:
        """Branch and uncommitted file count for the status strip; empty branch outside git."""
        from redsquirrel.changes.git_workspace import GitRefused, GitWorkspace

        workspace = GitWorkspace(self._container.repository_service.root(RepoId(repo_id)))
        if not workspace.is_repository():
            return {"branch": "", "uncommitted": 0}
        try:
            return {"branch": workspace.current_branch(), "uncommitted": len(workspace.uncommitted())}
        except GitRefused:
            return {"branch": "", "uncommitted": 0}

    def undo(self, repo_id: str) -> dict[str, str]:
        return self._container.chat_service.undo(RepoId(repo_id))

    def redo(self, repo_id: str) -> dict[str, str]:
        return self._container.chat_service.redo(RepoId(repo_id))

    def pending(self, conversation_id: str) -> dict[str, Any]:
        return (
            self._container.chat_service.pending_interrupt(
                ConversationId(conversation_id)
            )
            or {}
        )

    def pin(self, conversation_id: str, request: PinRequest) -> dict[str, str]:
        cid = ConversationId(conversation_id)
        conversation = self._container.chat.get_conversation(cid)
        if conversation is None:
            raise ConversationNotFound(f"unknown conversation {conversation_id}")
        source = self._container.files.get_by_path(conversation.repo_id, request.rel_path)
        self._container.chat.pin(cid, source.id)
        return {"pinned": request.rel_path}

    def unpin(self, conversation_id: str, rel_path: str) -> dict[str, str]:
        cid = ConversationId(conversation_id)
        conversation = self._container.chat.get_conversation(cid)
        if conversation is None:
            raise ConversationNotFound(f"unknown conversation {conversation_id}")
        source = self._container.files.get_by_path(conversation.repo_id, rel_path)
        self._container.chat.unpin(cid, source.id)
        return {"unpinned": rel_path}

    def working_set(self, conversation_id: str) -> list[dict[str, str]]:
        """Files this conversation already used; they start the next question."""
        return self._container.working_set.list(conversation_id)

    def exclude_from_working_set(self, conversation_id: str, rel_path: str) -> dict[str, str]:
        self._container.working_set.exclude(conversation_id, rel_path)
        return {"rel_path": rel_path, "status": "excluded"}

    def pins(self, conversation_id: str) -> list[dict[str, Any]]:
        return [
            {"rel_path": pin.rel_path, "file_id": pin.file_id}
            for pin in self._container.chat.pinned(ConversationId(conversation_id))
        ]

    def models(self) -> list[dict[str, str]]:
        """Every configured task profile with its provider:model, for the model selector."""
        settings = self._container.settings
        rows = []
        for profile, target in dataclasses.asdict(settings.models).items():
            provider = target.split(":", 1)[0]
            kind = settings.providers[provider].kind if provider in settings.providers else "unknown"
            rows.append({"profile": profile, "target": target, "provider": provider, "kind": kind})
        return rows

    def providers(self) -> list[dict[str, Any]]:
        """Configured model servers and whether their key is present in this process."""
        return [{"name": name, "kind": provider.kind, "base_url": provider.base_url,
                 "api_key_env": provider.api_key_env,
                 "has_key": bool(provider.api_key_env and os.environ.get(provider.api_key_env))}
                for name, provider in self._container.settings.providers.items()]

    def set_api_key(self, api_key_env: str, value: str) -> dict[str, Any]:
        """Hands a key to this process only (the UI keeps it in Windows Credential Manager).
        Accepted only for a variable a configured provider actually reads."""
        known = {p.api_key_env for p in self._container.settings.providers.values() if p.api_key_env}
        if api_key_env not in known:
            return {"ok": False, "error": f"{api_key_env!r} is not used by any provider"}
        if value:
            os.environ[api_key_env] = value
        else:
            os.environ.pop(api_key_env, None)
        return {"ok": True, "error": ""}

    def check_model(self, target: str) -> dict[str, Any]:
        """The model selector's "home" check. Verifies configuration and key presence
        without spending tokens; the first real call confirms the rest."""
        try:
            self._container.models.resolve_target(target).health()
            return {"target": target, "ok": True, "error": ""}
        except Exception as exc:  # noqa: BLE001 - reported to the UI, not raised
            return {"target": target, "ok": False, "error": str(exc)}

    def recall(self, repo_id: str, query: str = "") -> list[dict[str, Any]]:
        """Remembered entries for this repository and user, newest first."""
        return [dataclasses.asdict(entry) for entry in self._container.memory.recall(repo_id, query)]

    def atlas(self, repo_id: str) -> dict[str, Any]:
        """The repository overview built after the last index run (empty before the first)."""
        from redsquirrel.graph.atlas import load_atlas

        return load_atlas(self._container.db, repo_id) or {}

    def get_proposal(self, proposal_id: str) -> dict[str, Any]:
        proposal = self._container.proposal_service.get(ProposalId(proposal_id))
        if proposal is None:
            raise ProposalNotFound(f"unknown proposal {proposal_id}")
        return {
            "id": proposal.id,
            "status": proposal.status.value,
            "summary": proposal.summary,
            "rationale": proposal.rationale,
            "files": [
                {
                    "rel_path": file.rel_path,
                    "original_text": file.original_text,
                    "proposed_text": file.proposed_text,
                }
                for file in proposal.files
            ],
            "diffs": [
                {
                    "rel_path": diff.rel_path,
                    "unified": diff.unified,
                    "lines_added": diff.lines_added,
                    "lines_removed": diff.lines_removed,
                    "hunks": self._coloured_hunks(proposal, diff.rel_path),
                }
                for diff in proposal.diffs
            ],
        }

    @staticmethod
    def _coloured_hunks(proposal: Any, rel_path: str) -> list[dict[str, Any]]:
        """Hunks with word-level and syntax spans, rebuilt from the stored texts.

        Built when the proposal is opened (on the bridge worker, never per frame).
        Empty when the original text was not kept (privacy setting); the UI then
        falls back to the plain unified text.
        """
        from redsquirrel.changes.differ import make_diff

        file = next((f for f in proposal.files if f.rel_path == rel_path), None)
        if file is None or not file.original_text:
            return []
        diff = make_diff(rel_path, file.original_text, file.proposed_text)
        return [{"old_start": h.old_start, "new_start": h.new_start, "lines": h.lines,
                 "spans": [[list(span) for span in line] for line in h.spans]}
                for h in diff.hunks]

    def apply(self, proposal_id: str, repo_id: str) -> dict[str, Any]:
        pid = ProposalId(proposal_id)
        root = self._container.repository_service.root(RepoId(repo_id))
        self._container.apply_service.approve(pid)
        proposal = self._container.apply_service.apply(pid, root)
        return {
            "status": proposal.status.value,
            "backup_dir": proposal.applied_backup_dir,
        }

    def reject(self, proposal_id: str) -> dict[str, str]:
        self._container.proposal_service.reject(ProposalId(proposal_id))
        return {"status": "rejected"}

    def revert(self, proposal_id: str, repo_id: str) -> dict[str, str]:
        root = self._container.repository_service.root(RepoId(repo_id))
        self._container.apply_service.revert(ProposalId(proposal_id), root)
        return {"status": "reverted"}

    def trace(self, trace_id: str) -> dict[str, Any]:
        trace = self._container.traces.get(trace_id)
        if trace is None:
            raise TraceNotFound(f"unknown trace {trace_id}")
        return trace

    def repository_profile(self, repo_id: str) -> dict[str, Any]:
        rid = RepoId(repo_id)
        rows = self._container.db.connection.execute(
            "SELECT language, COUNT(*) c FROM files WHERE repo_id = ? "
            "AND language IN ('doc', 'build') GROUP BY language",
            (rid,),
        ).fetchall()
        return {
            "documents": {row["language"]: int(row["c"]) for row in rows},
            "chunks": self._container.docs.count(rid),
            "sections": self._container.profiles.sections(rid),
            "sources": self._container.profiles.sources(rid),
        }

    def purge(self, categories: set[str]) -> list[str]:
        connection = self._container.db.connection
        removed: list[str] = []
        table_groups = {
            "traces": ("traces", ("trace_steps", "traces")),
            "proposals": (
                "change_proposals",
                ("proposal_files", "change_proposals"),
            ),
            "profile": (
                "repo_profile",
                ("repo_profile_source", "repo_profile"),
            ),
            "docs": ("doc_chunks", ("doc_chunks",)),
            "chats": (
                "messages",
                ("messages", "pinned_context", "conversations"),
            ),
        }
        for category, (count_table, tables) in table_groups.items():
            if category not in categories:
                continue
            count = int(
                connection.execute(
                    f"SELECT COUNT(*) c FROM {count_table}"
                ).fetchone()["c"]
            )
            for table in tables:
                connection.execute(f"DELETE FROM {table}")
            removed.append(f"{count} {category} record(s)")
        if "checkpoints" in categories:
            path = self._container.settings.checkpoint_db_path
            if path.exists():
                path.unlink()
            removed.append("suspended agent state")
        if "logs" in categories:
            count = 0
            for log_file in self._container.settings.data_dir.glob("redsquirrel.log*"):
                log_file.unlink()
                count += 1
            removed.append(f"{count} log file(s)")
        if removed:
            connection.execute("VACUUM")
        return removed

    def health(self) -> HealthResponse:
        status = self._container.startup_checks()
        return HealthResponse(
            ok=status["sqlite"] and status["model"],
            sqlite=status["sqlite"],
            model=status["model"],
            graph=status["graph"],
            graph_backend=status["graph_backend"],
            model_error=status.get("model_error"),
            model_path=status["model_path"],
            model_sha256=status.get("model_sha256"),
            n_ctx=status["n_ctx"],
            n_gpu_layers=status["n_gpu_layers"],
            agent_budget=status.get("agent_budget", 2),
            low_ram_mode=status.get("low_ram_mode", True),
            approved_models=self._container.settings.agent_models.approved_models,
            graph_error=status.get("graph_error"),
            parser_backend=status.get("parser_backend", "treesitter"),
        )

    def _tool_context(self, repo_id: str) -> Any:
        rid = RepoId(repo_id)
        return self._container.chat_service._tool_context_factory(
            repo_id, self._container.repository_service.root(rid), None
        )
