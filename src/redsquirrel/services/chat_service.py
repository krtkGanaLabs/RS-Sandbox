"""Chat use cases: ask a question, resume an approval, read history.

Owns the LangGraph thread lifecycle. One LangGraph thread per conversation, so
a suspended approval belongs to the conversation it came from and resuming is a
matter of replaying that thread id.
"""

from __future__ import annotations

import threading
from collections.abc import Iterator
from pathlib import Path
from typing import TYPE_CHECKING, Any

from redsquirrel.agent.graph import build_agent_graph
from redsquirrel.agent.runner import PENDING_KEY, RunCancelled
from redsquirrel.changes.git_workspace import GitRefused, GitWorkspace
from redsquirrel.agent.state import AgentDeps, AgentState
from redsquirrel.config import agent_runtime_limits
from redsquirrel.domain.ids import ConversationId, RepoId
from redsquirrel.llm.base import CancelToken
from redsquirrel.domain.models import Role
from redsquirrel.logging import get_logger
from redsquirrel.observability.trace import TraceRecorder

if TYPE_CHECKING:
    from redsquirrel.services.container import Container

log = get_logger(__name__)


class ChatService:
    def __init__(self, container: "Container") -> None:
        self.c = container
        self._redo: dict[str, list[str]] = {}   # repo id -> undone commits, newest last
        self._redo_lock = threading.Lock()

    # ------------------------------------------------------------ plumbing
    def _tool_context_factory(self, repo_id: str, root: Path, recorder: TraceRecorder | None) -> Any:
        from redsquirrel.agent.tools.base import ToolContext

        return ToolContext(
            repo_id=RepoId(repo_id), root=root, files=self.c.files, symbols=self.c.symbols,
            search=self.c.search, graph=self.c.graph_queries,
            retrieval=self.c.settings.retrieval, recorder=recorder, memory=self.c.memory,
        )

    def _deps(
        self, recorder: TraceRecorder, cancel: CancelToken | None = None, model: str = ""
    ) -> AgentDeps:
        llm = self.c.models.resolve_target(model) if model else self.c.llm
        return AgentDeps(
            settings=self.c.settings, llm=llm, files=self.c.files,
            symbols=self.c.symbols, chat=self.c.chat, search=self.c.search,
            expander=self.c.expander, context_builder=self.c.context_builder,
            tool_context_factory=self._tool_context_factory,
            proposal_service=self.c.proposal_service, models=self.c.agent_models,
            ast_pruner=self.c.ast_pruner, coding_guidelines=self.c.coding_guidelines,
            recorder=recorder, cancel_token=cancel,
        )

    def _graph(self, deps: AgentDeps) -> Any:
        """Compile whichever topology is configured."""
        if self.c.settings.agent_mode == "tool_loop":
            if hasattr(deps.llm, "chat"):
                from redsquirrel.agent.loop_workflow import build_tool_loop_workflow
                from redsquirrel.agent.tool_loop import LoopLimits

                return build_tool_loop_workflow(
                    deps, self.c.apply_service, self.c.checkpointer,
                    tiers=set(self.c.settings.tool_tiers),
                    limits=LoopLimits(max_rounds=self.c.settings.loop_max_rounds),
                )
            log.warning("backend %s has no tool calling; using the fixed workflow",
                        type(deps.llm).__name__)
        if self.c.settings.agent_models.enabled and self.c.settings.agent_models.max_agents > 1:
            from redsquirrel.agent.agent_system import build_refactored_agent_graph
            return build_refactored_agent_graph(
                deps, self.c.apply_service, self.c.checkpointer
            )
        return build_agent_graph(deps, self.c.apply_service, self.c.checkpointer)

    def _thread(self, conversation_id: ConversationId) -> dict[str, Any]:
        """Thread identity, plus a step budget the topology can actually reach."""
        models = getattr(self.c.settings, "agent_models", None)
        limits = agent_runtime_limits(self.c.settings)
        subtasks = getattr(models, "max_subtasks", 4)
        corrections = getattr(models, "max_correction_attempts", 2)
        evidence = getattr(models, "max_evidence_rounds", 2)
        if getattr(models, "low_ram_mode", False):
            subtasks = min(subtasks, 2)
            corrections = min(corrections, 1)
            evidence = min(evidence, 1)
        budget = subtasks * (3 + 2 * corrections + 3 * evidence) + limits.recursion_limit_base
        return {
            "thread_id": f"conv-{conversation_id}",
            "max_steps": max(limits.recursion_limit_base, budget),
        }

    # ------------------------------------------------------------ use cases
    def create_conversation(self, repo_id: RepoId, title: str = "New conversation") -> Any:
        return self.c.chat.create_conversation(repo_id, title)

    def _build_ask(
        self,
        conversation_id: ConversationId,
        question: str,
        cancel: CancelToken | None = None,
        mode: str = "ask",
        model: str = "",
    ) -> tuple[Any, AgentDeps, AgentState, TraceRecorder]:
        """Shared setup for blocking and streaming ask paths."""
        conversation = self.c.chat.get_conversation(conversation_id)
        if conversation is None:
            raise KeyError(f"unknown conversation {conversation_id}")
        repo = self.c.repository_service.get(conversation.repo_id)

        recorder = TraceRecorder(
            conversation_id,
            conversation.repo_id,
            question,
            store_payloads=self.c.settings.privacy.store_trace_payloads,
            model_provenance=self.c.llm.provenance(),
        )
        deps = self._deps(recorder, cancel, model)
        graph = self._graph(deps)

        self.c.chat.add_message(conversation_id, Role.USER, question)

        state: AgentState = {
            "question": question,
            "raw_query": question,
            "repo_id": conversation.repo_id,
            "repo_root": repo.root_path,
            "conversation_id": conversation_id,
            "pinned_paths": [p.rel_path for p in self.c.chat.pinned(conversation_id)],
            "history": [
                {"role": m.role.value, "content": m.content}
                for m in self.c.chat.recent_turns(conversation_id, 6)[:-1]
            ],
            "trace_id": recorder.trace.id,
            "plan_changes": self.c.settings.plan_changes and mode == "build",
            "tool_tiers": self._tiers_for(mode),
            "model_target": model,
        }
        if self.c.settings.agent_mode == "tool_loop":
            state.update(self._seed(deps, conversation_id, conversation.repo_id, repo.root_path, question,
                                    state["pinned_paths"]))
        return graph, deps, state, recorder

    def _seed(self, deps: AgentDeps, conversation_id: ConversationId, repo_id: str, root: str, question: str,
              pinned: list[str]) -> dict[str, Any]:
        """Starting context for the first message; a failure only means the model searches itself."""
        from redsquirrel.agent.context_seed import build_seed

        working = [entry["rel_path"] for entry in self.c.working_set.list(str(conversation_id))
                   if entry["rel_path"] not in pinned]
        try:
            seed = build_seed(deps, repo_id, root, question, pinned, working)
        except Exception as exc:  # noqa: BLE001
            log.info("no starting context for %s: %s", conversation_id, exc)
            return {}
        return {"seed_text": seed["text"], "seed_files": seed["files"], "seed_tokens": seed["tokens"]}

    def _tiers_for(self, mode: str) -> list[str]:
        """Ask mode reads only; Build mode may also propose edits (always approved by a person)."""
        allowed = set(self.c.settings.tool_tiers)
        return sorted(allowed if mode == "build" else allowed & {"read"})

    def ask(
        self,
        conversation_id: ConversationId,
        question: str,
        cancel: CancelToken | None = None,
        mode: str = "ask",
        model: str = "",
    ) -> dict[str, Any]:
        graph, _deps, state, recorder = self._build_ask(
            conversation_id, question, cancel, mode, model
        )
        return self._run(graph, state, conversation_id, recorder, cancel)

    def ask_stream(
        self,
        conversation_id: ConversationId,
        question: str,
        cancel: CancelToken | None = None,
        mode: str = "ask",
        model: str = "",
    ) -> Iterator[dict[str, Any]]:
        """The same run as :meth:`ask`, reported as it happens."""

        from redsquirrel.agent.events import DONE, ERROR, START, EventStream

        graph, deps, state, recorder = self._build_ask(
            conversation_id, question, cancel, mode, model
        )
        stream = EventStream()
        deps.emit = stream.emit

        def run() -> None:
            try:
                if state.get("seed_files") is not None:
                    stream.emit({"type": "context", "files": state["seed_files"], "tokens": state.get("seed_tokens", 0)})
                result = graph.invoke(state, cancel=cancel, **self._thread(conversation_id))
                payload = self._finish(result, conversation_id, recorder)
                stream.emit({"type": DONE, **payload})
            except RunCancelled:
                stream.emit({"type": DONE, **self._cancelled(recorder)})
            except Exception as exc:                    # noqa: BLE001 - reported, not swallowed
                log.exception("streaming run failed for %s", conversation_id)
                try:
                    self.c.traces.save(recorder.finish("error", str(exc)))
                except Exception:                       # noqa: BLE001
                    log.exception("could not save the failed trace")
                stream.emit({"type": ERROR, "message": str(exc),
                             "trace_id": recorder.trace.id})
            finally:
                stream.close()

        worker = threading.Thread(target=run, name=f"redsquirrel-ask-{conversation_id}", daemon=True)
        worker.start()

        yield {"type": START, "trace_id": recorder.trace.id}
        yield from stream.drain()
        if stream.dropped:
            log.warning("dropped %d progress events for %s", stream.dropped, conversation_id)

    def resume(
        self, conversation_id: ConversationId, decision: str, note: str = "",
        cancel: CancelToken | None = None,
    ) -> dict[str, Any]:
        """Continue a run suspended at the approval interrupt."""
        from redsquirrel.agent.runner import Resume

        recorder = TraceRecorder(
            conversation_id,
            None,
            f"resume:{decision}",
            store_payloads=self.c.settings.privacy.store_trace_payloads,
            model_provenance=self.c.llm.provenance(),
        )
        # Resume with the model the run started with.
        saved = self.c.checkpointer.load(self._thread(conversation_id)["thread_id"])
        model = (saved[1].get("model_target") or "") if saved else ""
        deps = self._deps(recorder, cancel, model=model)
        graph = self._graph(deps)
        command = Resume({"decision": decision, "note": note})
        return self._run(graph, command, conversation_id, recorder, cancel)

    def _run(
        self, graph: Any, payload: Any, conversation_id: ConversationId, recorder: TraceRecorder,
        cancel: CancelToken | None = None,
    ) -> dict[str, Any]:
        try:
            result = graph.invoke(payload, cancel=cancel, **self._thread(conversation_id))
        except RunCancelled:
            return self._cancelled(recorder)
        except Exception as exc:
            self.c.traces.save(recorder.finish("error", str(exc)))
            raise
        return self._finish(result, conversation_id, recorder)

    def _cancelled(self, recorder: TraceRecorder) -> dict[str, Any]:
        self.c.traces.save(recorder.finish("cancelled"))
        return {"status": "cancelled", "answer": "", "trace_id": recorder.trace.id}

    def _finish(
        self, result: dict[str, Any], conversation_id: ConversationId, recorder: TraceRecorder
    ) -> dict[str, Any]:
        """Persist the outcome of a completed run and describe it.

        Shared by the blocking and the streaming paths so that the two cannot
        drift - the streamed answer and the stored answer are produced by the
        same few lines.
        """
        config = self._thread(conversation_id)

        pending = result.get("__interrupt__")
        if pending:
            interrupt_value = pending[0].value if hasattr(pending[0], "value") else pending[0]
            self.c.traces.save(recorder.finish("awaiting_approval"))
            return {
                "status": "awaiting_approval",
                "interrupt": interrupt_value,
                "trace_id": recorder.trace.id,
            }

        if result.get("applied_paths"):
            with self._redo_lock:
                self._redo.pop(result.get("repo_id", ""), None)   # a new step ends the redo history
            self._refresh_index(result.get("repo_id", ""))
        self._remember_working_set(conversation_id, result)
        answer = result.get("answer", "")
        if answer:
            self.c.chat.add_message(
                conversation_id, Role.ASSISTANT, answer, trace_id=recorder.trace.id
            )
        self.c.traces.save(recorder.finish("ok"))
        if self.c.settings.privacy.purge_checkpoints_on_completion:
            from redsquirrel.agent.checkpointer import purge_thread

            purge_thread(self.c.settings.checkpoint_db_path,
                         config["thread_id"])
        return {
            "status": "completed",
            "answer": answer,
            "citations": result.get("citations", []),
            "intent": result.get("intent"),
            "proposal_id": result.get("proposal_id"),
            "trace_id": recorder.trace.id,
            "context_tokens": (result.get("context") or {}).get("token_estimate", 0),
            "dropped_chunks": (result.get("context") or {}).get("dropped_chunks", 0),
            "final_payload": result.get("final_payload") or {},
            "context_provenance": result.get("context_provenance") or [],
            "degraded_reasons": result.get("degraded_reasons") or [],
            "context": {"files": result.get("seed_files") or [], "tokens": result.get("seed_tokens", 0)},
        }

    def _remember_working_set(self, conversation_id: ConversationId, result: dict[str, Any]) -> None:
        """Files the agent actually read, cited or changed become this conversation's working set."""
        read = [c["rel_path"] for c in result.get("citations") or [] if c.get("rel_path")]
        if read:
            self.c.working_set.add(str(conversation_id), read, "read")
        if result.get("applied_paths"):
            self.c.working_set.add(str(conversation_id), list(result["applied_paths"]), "edited")

    # ------------------------------------------------------------ undo / redo
    def undo(self, repo_id: RepoId) -> dict[str, str]:
        """Take back the newest approved step on the generated branch."""
        workspace = self._workspace(repo_id)
        with self._redo_lock:
            commit, subject = workspace.undo_last(self.c.settings.git.branch_prefix)
            self._redo.setdefault(str(repo_id), []).append(commit)
        self._refresh_index(str(repo_id))
        return {"action": "undo", "commit": commit[:10], "summary": subject,
                "branch": workspace.current_branch()}

    def redo(self, repo_id: RepoId) -> dict[str, str]:
        """Bring back the step undone last, if the branch has not moved since."""
        workspace = self._workspace(repo_id)
        with self._redo_lock:
            stack = self._redo.get(str(repo_id)) or []
            if not stack:
                raise GitRefused("nothing to redo")
            subject = workspace.redo(stack[-1], self.c.settings.git.branch_prefix)
            commit = stack.pop()
        self._refresh_index(str(repo_id))
        return {"action": "redo", "commit": commit[:10], "summary": subject,
                "branch": workspace.current_branch()}

    def _workspace(self, repo_id: RepoId) -> GitWorkspace:
        repo = self.c.repository_service.get(repo_id)
        return GitWorkspace(Path(repo.root_path))

    def _refresh_index(self, repo_id: str) -> None:
        """Incremental re-index after an apply, so the next question sees the change."""
        if not repo_id:
            return
        try:
            self.c.indexing_service.start(RepoId(repo_id))
        except Exception as exc:  # noqa: BLE001 - an index already running covers it
            log.info("index refresh after apply skipped: %s", exc)

    # ------------------------------------------------------------- history
    def messages(self, conversation_id: ConversationId) -> list[dict[str, Any]]:
        return [
            {"id": m.id, "role": m.role.value, "content": m.content,
             "created_at": m.created_at.isoformat(), "trace_id": m.trace_id}
            for m in self.c.chat.messages(conversation_id)
        ]

    def pending_interrupt(self, conversation_id: ConversationId) -> dict[str, Any] | None:
        """What this conversation is waiting on, if anything."""
        saved = self.c.checkpointer.load(self._thread(conversation_id)["thread_id"])
        pending = saved[1].get(PENDING_KEY) if saved else None
        return {"interrupt": pending} if pending else None
