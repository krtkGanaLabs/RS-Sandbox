"""Composition root.

Every dependency is constructed exactly once, here. Nothing else in the codebase
imports a concrete database or model backend to build it - consumers receive the
protocol they need.
"""

from __future__ import annotations

from functools import cached_property
from importlib import resources
from typing import Any

from redsquirrel.config import Settings, get_settings
from redsquirrel.graph.sqlite_backend import (
    SqliteGraphClient,
    SqliteGraphQueries,
    SqliteGraphWriter,
)
from redsquirrel.errors import ModelUnavailable
from redsquirrel.llm.model_registry import AgentModelRegistry
from redsquirrel.llm.base import LlmBackend
from redsquirrel.logging import configure_logging, get_logger
from redsquirrel.observability.store import TraceStore
from redsquirrel.retrieval.context_builder import ContextBuilder
from redsquirrel.retrieval.graph_expand import GraphExpander
from redsquirrel.retrieval.search import CodeSearch
from redsquirrel.storage.engine import Database
from redsquirrel.storage.migrator import migrate
from redsquirrel.storage.repositories.chat_repo import ChatDao
from redsquirrel.storage.repositories.config_repo import ConfigDao
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.index_repo import IndexRunDao
from redsquirrel.storage.repositories.proposal_repo import ProposalDao
from redsquirrel.storage.repositories.reference_repo import ReferenceDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

log = get_logger(__name__)


class Container:
    def __init__(self, settings: Settings | None = None) -> None:
        self.settings = settings or get_settings()
        self.settings.ensure_dirs()
        configure_logging(self.settings.log_level, self.settings.data_dir)
        if self.settings.agent_models.low_ram_mode:
            log.info("low-RAM mode enabled: conservative agent and retrieval budgets active")
        else:
            log.info("low-RAM mode disabled: full agent and retrieval budgets active")
        if self.settings.agent_models.approved_models:
            log.info(
                "approved model allowlist active: %s",
                ", ".join(self.settings.agent_models.approved_models),
            )
        log.info("agent budget set to %d", self.settings.agent_models.max_agents)

    # -- infrastructure ----------------------------------------------------
    @cached_property
    def db(self) -> Database:
        db = Database(self.settings.db_path)
        migrate(db)
        from redsquirrel.storage.retention import apply_retention

        done = apply_retention(db, self.settings.retention.archive_after_days,
                               self.settings.retention.trace_days)
        if any(done.values()):
            log.info("retention: %s", done)
        return db

    @cached_property
    def graph_client(self) -> SqliteGraphClient:
        return SqliteGraphClient(self.db)

    @cached_property
    def agent_models(self) -> AgentModelRegistry:
        return AgentModelRegistry.from_backend(self.llm)

    @cached_property
    def llm(self) -> LlmBackend:
        """The configured backend. Everything else sees only ``LlmBackend``."""
        if self.settings.llm_backend == "local":
            import importlib.util

            if importlib.util.find_spec("llama_cpp") is None:
                raise ModelUnavailable(
                    "llm_backend is 'local' but this build has no local model support "
                    "(package with -LocalLlm)")
            from redsquirrel.llm.llama_backend import LlamaBackend

            return LlamaBackend(self.settings.llm)
        if self.settings.llm_backend != "remote":
            raise ValueError(f"llm_backend must be 'remote' or 'local', not {self.settings.llm_backend!r}")
        return self.models.resolve("answer")

    @cached_property
    def models(self) -> "ModelRouter":
        """Per-task model routing (``classify``, ``answer``, ``deep``, ``logs``)."""
        from redsquirrel.llm.providers import ModelRouter

        return ModelRouter(self.settings.providers, self.settings.models)

    @cached_property
    def coding_guidelines(self) -> str:
        return resources.files("redsquirrel.llm").joinpath("coding_guidelines.md").read_text(
            encoding="utf-8"
        )

    # -- data access -------------------------------------------------------
    @cached_property
    def repos(self) -> RepositoryDao:
        return RepositoryDao(self.db)

    @cached_property
    def files(self) -> FileDao:
        return FileDao(self.db)

    @cached_property
    def profiles(self) -> Any:
        from redsquirrel.storage.repositories.profile_repo import ProfileDao
        return ProfileDao(self.db)

    @cached_property
    def docs(self) -> Any:
        from redsquirrel.storage.repositories.doc_repo import DocDao
        return DocDao(self.db)

    @cached_property
    def references(self) -> ReferenceDao:
        return ReferenceDao(self.db)

    @cached_property
    def symbols(self) -> SymbolDao:
        return SymbolDao(self.db)

    @cached_property
    def chat(self) -> ChatDao:
        return ChatDao(self.db)

    @cached_property
    def working_set(self) -> "WorkingSetDao":
        from redsquirrel.storage.repositories.working_set_repo import WorkingSetDao

        return WorkingSetDao(self.db)

    @cached_property
    def memory(self) -> "MemoryDao":
        from redsquirrel.storage.repositories.memory_repo import MemoryDao

        return MemoryDao(self.db)

    @cached_property
    def index_runs(self) -> IndexRunDao:
        return IndexRunDao(self.db)

    @cached_property
    def proposals_dao(self) -> ProposalDao:
        return ProposalDao(self.db)

    @cached_property
    def config(self) -> ConfigDao:
        return ConfigDao(self.db)

    @cached_property
    def traces(self) -> TraceStore:
        return TraceStore(self.db)

    # -- domain services ---------------------------------------------------
    @cached_property
    def graph_queries(self) -> SqliteGraphQueries:
        return SqliteGraphQueries(self.db, self.settings.retrieval.min_edge_confidence)

    @cached_property
    def graph_writer(self) -> SqliteGraphWriter:
        return SqliteGraphWriter(self.db)

    @cached_property
    def search(self) -> CodeSearch:
        return CodeSearch(self.symbols, self.files)

    @cached_property
    def expander(self) -> GraphExpander:
        return GraphExpander(self.graph_queries, self.settings.retrieval.max_graph_facts)

    @cached_property
    def context_builder(self) -> ContextBuilder:
        return ContextBuilder(
            self.files, self.symbols, self.settings.retrieval, self.llm.tokenize
        )

    @cached_property
    def ast_pruner(self) -> Any:
        from redsquirrel.retrieval.ast_pruner import AstPruner

        return AstPruner(
            self.files, self.symbols, self.search, self.expander,
            self.settings.retrieval, self.llm.tokenize,
            profiles=self.profiles, docs=self.docs,
            references=self.references,
        )

    @cached_property
    def proposal_service(self) -> Any:
        from redsquirrel.changes.proposal_service import ProposalService

        return ProposalService(self.proposals_dao,
                               store_original=self.settings.privacy.store_proposal_original)

    @cached_property
    def apply_service(self) -> Any:
        from redsquirrel.changes.apply_service import ApplyService

        return ApplyService(self.proposals_dao, self.settings.backup_dir)

    @cached_property
    def checkpointer(self) -> Any:
        from redsquirrel.agent.checkpointer import build_checkpointer

        return build_checkpointer(self.settings.checkpoint_db_path)

    # -- application services ---------------------------------------------
    @cached_property
    def repository_service(self) -> Any:
        from redsquirrel.services.repository_service import RepositoryService

        return RepositoryService(self.repos, self.files, self.symbols)

    @cached_property
    def indexing_service(self) -> Any:
        from redsquirrel.services.indexing_service import IndexingService

        return IndexingService(
            settings=self.settings, repos=self.repos, files=self.files,
            symbols=self.symbols, runs=self.index_runs, writer=self.graph_writer,
            graph_client=self.graph_client, references=self.references,
            profiles=self.profiles, docs=self.docs,
        )

    @cached_property
    def chat_service(self) -> Any:
        from redsquirrel.services.chat_service import ChatService

        return ChatService(self)

    # -- lifecycle ---------------------------------------------------------
    def startup_checks(self) -> dict[str, Any]:
        """Called at boot and exposed at /health."""
        status: dict[str, Any] = {
            "sqlite": True, "model": False, "graph": False, "graph_backend": "sqlite",
        }
        try:
            info = self.llm.ensure_model()
            approved = self.settings.agent_models.approved_models
            if approved and info.name not in approved and info.sha256 not in approved:
                raise RuntimeError(
                    f"model {info.name!r} is not in the approved model allowlist"
                )
            status["model"] = True
            status["agent_budget"] = self.settings.agent_models.max_agents
            status["low_ram_mode"] = self.settings.agent_models.low_ram_mode
            status["approved_models"] = list(self.settings.agent_models.approved_models)
            status["model_path"] = info.path
            status["model_sha256"] = info.sha256
        except Exception as exc:
            status["model_error"] = str(exc)
            status["model_path"] = str(self.settings.llm.model_path)
            status["model_sha256"] = None
        status["n_ctx"] = self.settings.llm.n_ctx
        status["n_gpu_layers"] = self.settings.llm.n_gpu_layers
        status["agent_budget"] = self.settings.agent_models.max_agents
        status["low_ram_mode"] = self.settings.agent_models.low_ram_mode
        try:
            self.graph_client.verify()
            self.graph_client.ensure_schema()
            status["graph"] = True
        except Exception as exc:
            status["graph_error"] = str(exc)

        status["parser_backend"] = self.settings.index.parser_backend
        return status

    def close(self) -> None:
        self.graph_client.close()
        self.agent_models.close()
        if "models" in self.__dict__:
            self.models.close()
        self.db.close()
