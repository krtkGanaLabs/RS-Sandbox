"""Configuration. Local-only by construction.

Precedence: environment (``CAIRN_*``) > ``config/local.toml`` > defaults.
Nested settings use ``__``, e.g. ``CAIRN_LLM__MODEL_PATH``.
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

from pydantic import BaseModel, Field
from pydantic_settings import BaseSettings, SettingsConfigDict

class LlmSettings(BaseModel):
    model_path: Path = Path("D:/0_Code/CodeAnalysis_Agentic/third_party/GGUF/qwen2.5-1.5b-instruct-q5_k_m.gguf")
    n_ctx: int = 8192
    n_threads: int = 0
    n_batch: int = 512
    n_gpu_layers: int = 0
    seed: int = 0
    temperature: float = 0.1
    top_p: float = 0.95
    top_k: int = 40
    min_p: float = 0.05
    repeat_penalty: float = 1.1
    allowed_models: list[str] = Field(default_factory=list)
    """Allowlist of approved GGUF filenames or SHA-256 hashes."""


class AgentModelTierSettings(BaseModel):
    """Per-role prompt budget and sampler override for one shared context."""

    num_ctx: int
    temperature: float = 0.0


class AgentModelsSettings(BaseModel):
    """Small planner, capable code worker, and small presentation model."""

    supervisor: AgentModelTierSettings = Field(default_factory=lambda: AgentModelTierSettings(
        num_ctx=1024
    ))
    worker: AgentModelTierSettings = Field(default_factory=lambda: AgentModelTierSettings(
        num_ctx=4096, temperature=0.1
    ))
    synthesizer: AgentModelTierSettings = Field(default_factory=lambda: AgentModelTierSettings(
        num_ctx=2048
    ))
    max_subtasks: int = Field(default=4, ge=1, le=8)
    max_correction_attempts: int = Field(default=2, ge=0, le=4)
    max_evidence_rounds: int = Field(default=2, ge=0, le=3)
    max_agents: int = Field(default=2, ge=1, le=2)
    approved_models: list[str] = Field(default_factory=list)
    low_ram_mode: bool = True

    enabled: bool = True


class AgentRuntimeLimits(BaseModel):
    context_token_budget: int = 3500
    max_chunks: int = 8
    max_graph_facts: int = 20
    pinned_token_budget: int = 800
    recursion_limit_base: int = 18
    supervisor_num_predict: int = 192
    worker_num_predict: int = 512
    synthesizer_num_predict: int = 256


def agent_runtime_limits(settings: "Settings") -> AgentRuntimeLimits:
    if not settings.agent_models.low_ram_mode:
        return AgentRuntimeLimits(
            context_token_budget=settings.retrieval.context_token_budget,
            max_chunks=settings.retrieval.max_chunks,
            max_graph_facts=settings.retrieval.max_graph_facts,
            pinned_token_budget=settings.retrieval.pinned_token_budget,
            recursion_limit_base=25,
            supervisor_num_predict=384,
            worker_num_predict=900,
            synthesizer_num_predict=512,
        )
    return AgentRuntimeLimits()


class PrivacySettings(BaseModel):
    """Controls over what the tool keeps on disk."""

    store_trace_payloads: bool = False
    """Persist tool inputs and outputs in run traces."""

    store_proposal_original: bool = True
    """Keep the pre-change file content alongside a proposal."""

    purge_checkpoints_on_completion: bool = True
    """Delete a conversation's suspended agent state once its run finishes."""


class IndexSettings(BaseModel):
    parser_backend: str = "treesitter"
    max_file_bytes: int = 2_000_000
    worker_threads: int = 0  # 0 = os.cpu_count()
    include_globs: list[str] = Field(
        default_factory=lambda: ["**/*.c", "**/*.cc", "**/*.cpp", "**/*.cxx",
                                 "**/*.ixx", "**/*.cppm",
                                 "**/*.h", "**/*.hh", "**/*.hpp", "**/*.hxx", "**/*.inl"]
    )
    doc_globs: list[str] = Field(
        default_factory=lambda: [
            "**/*.md", "**/*.markdown", "**/*.rst", "**/*.txt", "**/*.adoc",
            "**/CMakeLists.txt", "**/*.cmake", "**/meson.build",
            "**/Makefile", "**/*.sln", "**/*.vcxproj",
        ]
    )
    """Documentation and build files: indexed and searchable, never parsed."""

    doc_max_bytes: int = Field(default=400_000, ge=1_000)
    """Cap document size so one large file does not dominate the index."""

    exclude_globs: list[str] = Field(
        default_factory=lambda: [
            # protobuf / flatbuffers / gRPC
            "**/*.pb.cc", "**/*.pb.h", "**/*_generated.h", "**/*.grpc.pb.*",
            # Qt
            "**/moc_*.cpp", "**/ui_*.h", "**/qrc_*.cpp",
            # common generator conventions
            "**/*.generated.*", "**/*_gen.cpp", "**/*_gen.h", "**/*.g.cpp",
            # lexer/parser output
            "**/lex.yy.c", "**/*.tab.c", "**/*.tab.h",
        ],
        description="Path patterns excluded even when the directory is indexed.",
    )
    exclude_dirs: list[str] = Field(
        default_factory=lambda: [
            # version control and editor state
            ".git", ".svn", ".vs", ".vscode", ".idea",
            # generated output that does live in its own directory
            "generated", "gen", "autogen", "vcpkg_installed", "conan", ".cache",
            # MSVC / MSBuild output
            "x64", "x86", "Win32", "Debug", "Release", "RelWithDebInfo", "ipch",
            # CMake / Ninja / general build output
            "build", "_build", "out", "cmake-build-debug", "cmake-build-release",
            "CMakeFiles", "bin", "obj",
            # macOS / Xcode
            "DerivedData", "Pods", "Carthage", ".build",
            # vendored dependencies
            "packages", "node_modules", "ThirdParty", "third_party", "extern",
            "external", "vendor", "vcpkg_installed", "conan",
        ]
    )


class RetrievalSettings(BaseModel):
    context_token_budget: int = 5000
    """Hard ceiling on retrieved code + facts."""
    max_chunks: int = 12
    max_graph_facts: int = 40
    graph_expand_depth: int = 1
    min_edge_confidence: float = 0.4
    chunk_context_lines: int = 4
    pinned_token_budget: int = 1200
    target_body_token_budget: int = 2400
    dependency_signature_limit: int = 24
    overview_symbol_limit: int = 40
    """How many declared types a repository overview lists."""


class Settings(BaseSettings):
    model_config = SettingsConfigDict(
        env_prefix="CAIRN_",
        env_nested_delimiter="__",
        env_file=".env",
        extra="ignore",
    )

    data_dir: Path = Field(default_factory=lambda: _default_data_dir())
    log_level: str = "INFO"
    llm: LlmSettings = Field(default_factory=LlmSettings)
    agent_models: AgentModelsSettings = Field(default_factory=AgentModelsSettings)
    privacy: PrivacySettings = Field(default_factory=PrivacySettings)
    index: IndexSettings = Field(default_factory=IndexSettings)
    retrieval: RetrievalSettings = Field(default_factory=RetrievalSettings)

    @property
    def db_path(self) -> Path:
        return self.data_dir / "cairn.db"

    @property
    def checkpoint_db_path(self) -> Path:
        """Separate file from the app DB."""
        return self.data_dir / "checkpoints.db"

    @property
    def backup_dir(self) -> Path:
        return self.data_dir / "backups"

    def ensure_dirs(self) -> None:
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self.backup_dir.mkdir(parents=True, exist_ok=True)

    @staticmethod
    def disable_third_party_telemetry() -> None:
        """Switch off tracing and telemetry in any dependency that offers it.

        Several libraries in this space ship a client that reports traces to a
        hosted service when an environment variable is set. None are enabled by
        default and we do not install the main offender, but on a tool whose
        entire premise is that proprietary code stays on the machine, "off by
        default" is worth converting into "off, explicitly, at startup".
        """
        for var in ("LANGCHAIN_TRACING_V2", "LANGSMITH_TRACING",
                    "LANGCHAIN_TRACING", "ANONYMIZED_TELEMETRY",
                    "SCARF_NO_ANALYTICS", "DO_NOT_TRACK"):
            if var in ("SCARF_NO_ANALYTICS", "DO_NOT_TRACK"):
                os.environ[var] = "1"      # these mean "opt out" when true
            else:
                os.environ[var] = "false"  # these mean "trace" when true


def _default_data_dir() -> Path:
    """Per-platform application data directory.

    Each platform's own convention, so the tool leaves nothing surprising
    behind: %LOCALAPPDATA% on Windows, ~/Library/Application Support on macOS,
    the XDG data directory elsewhere.
    """
    local = os.environ.get("LOCALAPPDATA")
    if local:  # Windows
        return Path(local) / "cairn"
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "cairn"
    xdg = os.environ.get("XDG_DATA_HOME")
    return (Path(xdg) if xdg else Path.home() / ".local" / "share") / "cairn"


_settings: Settings | None = None


def get_settings() -> Settings:
    global _settings
    if _settings is None:
        _settings = Settings()
        _settings.ensure_dirs()
        _settings.disable_third_party_telemetry()
    return _settings
