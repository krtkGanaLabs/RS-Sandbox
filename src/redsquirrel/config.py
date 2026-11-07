"""Configuration. Local-only by construction.

Precedence: environment (``REDSQUIRREL_*``) > ``config.toml`` > defaults.
Nested settings use ``__``, e.g. ``REDSQUIRREL_LLM__MODEL_PATH``. The config file is
``<data_dir>/config.toml`` (per user), or the path in ``REDSQUIRREL_CONFIG``.
"""

from __future__ import annotations

import dataclasses
import json
import os
import sys
from pathlib import Path
from typing import Mapping

from dataclasses import field

from redsquirrel.domain.records import check_range, record

@record
class LlmSettings:
    """Local GGUF model (llama.cpp). Used only when ``llm_backend = "local"``."""

    model_path: Path = Path("models/local.gguf")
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
    allowed_models: list[str] = field(default_factory=list)
    """Allowlist of approved GGUF filenames or SHA-256 hashes."""


@record
class ModelProfiles:
    """Which model each kind of task uses, as ``provider:model``. Plain strings
    passed through unchanged; no code depends on a particular model."""

    classify: str = "anthropic:claude-haiku-5-5"
    answer: str = "anthropic:claude-sonnet-5-5"
    deep: str = "anthropic:claude-opus-5-5"
    logs: str = "anthropic:claude-sonnet-5-5"
    """Customer logs. Point this at a local provider to keep them on site."""


@record
class ProviderSettings:
    """One model server, independent of the vendor. The key is read from the
    environment by name and never stored in config, workspaces or traces."""

    kind: str = "anthropic"
    """Wire protocol: ``anthropic``, ``chat_completions`` (llama.cpp server,
    vLLM, Azure and most other servers) or ``copilot`` (GitHub Copilot SDK)."""
    base_url: str = "https://api.anthropic.com"
    api_key_env: str = "ANTHROPIC_API_KEY"
    """Empty for a local server that needs no key."""
    max_tokens: int = 4096
    temperature: float = 0.0
    timeout_seconds: float = 120.0
    max_retries: int = 3
    cache_prompt: bool = True
    fixture_dir: Path | None = None
    """When set, responses are replayed from disk (tests, evals)."""


@record
class RetentionSettings:
    archive_after_days: int = 30
    """Conversations idle this long are archived (not deleted)."""
    trace_days: int = 7
    """Traces and tool payloads, which can contain code, are deleted after this."""


@record
class GitSettings:
    """Generated changes on their own local branch. Never pushes."""

    enabled: bool = True
    branch_prefix: str = "llmgen/"
    commit_each_step: bool = True


def _default_providers() -> dict[str, ProviderSettings]:
    return {
        "anthropic": ProviderSettings(),
        "local": ProviderSettings(kind="chat_completions", base_url="http://localhost:8080/v1",
                                  api_key_env="", timeout_seconds=300.0),
        # Uses the GitHub login of the Copilot CLI; no key in config.
        "copilot": ProviderSettings(kind="copilot", base_url="", api_key_env=""),
    }


@record
class AgentModelTierSettings:
    """Per-role prompt budget and sampler override for one shared context."""

    num_ctx: int
    temperature: float = 0.0


@record
class AgentModelsSettings:
    """Small planner, capable code worker, and small presentation model."""

    supervisor: AgentModelTierSettings = field(default_factory=lambda: AgentModelTierSettings(
        num_ctx=1024
    ))
    worker: AgentModelTierSettings = field(default_factory=lambda: AgentModelTierSettings(
        num_ctx=4096, temperature=0.1
    ))
    synthesizer: AgentModelTierSettings = field(default_factory=lambda: AgentModelTierSettings(
        num_ctx=2048
    ))
    max_subtasks: int = 4
    max_correction_attempts: int = 2
    max_evidence_rounds: int = 2
    max_agents: int = 2
    approved_models: list[str] = field(default_factory=list)
    low_ram_mode: bool = True

    enabled: bool = True

    def __post_init__(self) -> None:
        check_range("agent_models", "max_subtasks", self.max_subtasks, 1, 8)
        check_range("agent_models", "max_correction_attempts", self.max_correction_attempts, 0, 4)
        check_range("agent_models", "max_evidence_rounds", self.max_evidence_rounds, 0, 3)
        check_range("agent_models", "max_agents", self.max_agents, 1, 2)


@record
class AgentRuntimeLimits:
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


@record
class PrivacySettings:
    """Controls over what the tool keeps on disk."""

    store_trace_payloads: bool = False
    """Persist tool inputs and outputs in run traces."""

    store_proposal_original: bool = True
    """Keep the pre-change file content alongside a proposal."""

    purge_checkpoints_on_completion: bool = True
    """Delete a conversation's suspended agent state once its run finishes."""


@record
class IndexSettings:
    parser_backend: str = "treesitter"
    max_file_bytes: int = 2_000_000
    worker_threads: int = 0  # 0 = os.cpu_count()
    include_globs: list[str] = field(
        default_factory=lambda: ["**/*.c", "**/*.cc", "**/*.cpp", "**/*.cxx",
                                 "**/*.ixx", "**/*.cppm",
                                 "**/*.h", "**/*.hh", "**/*.hpp", "**/*.hxx", "**/*.inl"]
    )
    doc_globs: list[str] = field(
        default_factory=lambda: [
            "**/*.md", "**/*.markdown", "**/*.rst", "**/*.txt", "**/*.adoc",
            "**/CMakeLists.txt", "**/*.cmake", "**/meson.build",
            "**/Makefile", "**/*.sln", "**/*.vcxproj",
        ]
    )
    """Documentation and build files: indexed and searchable, never parsed."""

    doc_max_bytes: int = 400_000
    """Cap document size so one large file does not dominate the index."""

    exclude_globs: list[str] = field(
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
        metadata={"description": "Path patterns excluded even when the directory is indexed."},
    )
    exclude_dirs: list[str] = field(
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

    def __post_init__(self) -> None:
        check_range("index", "doc_max_bytes", self.doc_max_bytes, 1_000)


@record
class RetrievalSettings:
    context_token_budget: int = 5000
    """Hard ceiling on retrieved code + facts."""
    max_chunks: int = 12
    max_graph_facts: int = 40
    graph_expand_depth: int = 1
    min_edge_confidence: float = 0.4
    chunk_context_lines: int = 4
    pinned_token_budget: int = 1200
    seed_token_budget: int = 1500
    """Context found by local search and put in the first message, so the model rarely has to search."""
    target_body_token_budget: int = 2400
    dependency_signature_limit: int = 24
    overview_symbol_limit: int = 40
    """How many declared types a repository overview lists."""


@record
class Settings:
    data_dir: Path = field(default_factory=lambda: _default_data_dir())
    log_level: str = "INFO"
    llm_backend: str = "remote"
    agent_mode: str = "tool_loop"
    """``tool_loop`` (the model calls tools itself) or ``workflow`` (the fixed
    supervisor pipeline, for backends without tool calling)."""
    tool_tiers: list[str] = field(default_factory=lambda: ["read", "edit"])
    """Tool tiers a session may use. Edits always need a person's approval."""
    loop_max_rounds: int = 8
    plan_changes: bool = True
    """Change requests get a plan to approve first, then one commit per step."""
    git: GitSettings = field(default_factory=lambda: GitSettings())
    retention: RetentionSettings = field(default_factory=lambda: RetentionSettings())
    """``remote`` (a provider in ``provider``) or ``local`` (a GGUF in ``llm``)."""
    llm: LlmSettings = field(default_factory=LlmSettings)
    providers: dict[str, ProviderSettings] = field(default_factory=_default_providers)
    models: ModelProfiles = field(default_factory=ModelProfiles)
    agent_models: AgentModelsSettings = field(default_factory=AgentModelsSettings)
    privacy: PrivacySettings = field(default_factory=PrivacySettings)
    index: IndexSettings = field(default_factory=IndexSettings)
    retrieval: RetrievalSettings = field(default_factory=RetrievalSettings)

    def __post_init__(self) -> None:
        # A config file or env var that names one provider adds to the defaults
        # instead of replacing them all.
        merged = _default_providers()
        merged.update(self.providers)
        self.providers = merged

    @classmethod
    def load(cls, env: Mapping[str, str] | None = None) -> "Settings":
        """Defaults, then the per-user config file, then ``REDSQUIRREL_*`` variables."""
        env = os.environ if env is None else env
        data: dict = {}
        config_path = env.get("REDSQUIRREL_CONFIG")
        if config_path is None:
            data_dir = Path(env["REDSQUIRREL_DATA_DIR"]) if "REDSQUIRREL_DATA_DIR" in env else _default_data_dir()
            config_path = str(data_dir / "config.toml")
        if Path(config_path).is_file():
            import tomllib

            data = tomllib.loads(Path(config_path).read_text(encoding="utf-8"))
        for key, raw in env.items():
            if not key.startswith("REDSQUIRREL_") or key == "REDSQUIRREL_CONFIG":
                continue
            parts = key[len("REDSQUIRREL_"):].lower().split("__")
            node = data
            for part in parts[:-1]:
                node = node.setdefault(part, {})
            node[parts[-1]] = _parse_env_value(raw)
        # A partial provider entry (say only base_url) keeps the rest of its defaults.
        defaults = _default_providers()
        for name, raw in (data.get("providers") or {}).items():
            if isinstance(raw, dict):
                base = dataclasses.asdict(defaults.get(name, ProviderSettings()))
                base.update(raw)
                data["providers"][name] = base
        return cls(**data)

    @property
    def db_path(self) -> Path:
        return self.data_dir / "redsquirrel.db"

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


def _parse_env_value(raw: str):
    """JSON when it parses (numbers, booleans, lists), otherwise the raw text."""
    try:
        return json.loads(raw)
    except ValueError:
        return raw


def _default_data_dir() -> Path:
    """Per-platform application data directory.

    Each platform's own convention, so the tool leaves nothing surprising
    behind: %LOCALAPPDATA% on Windows, ~/Library/Application Support on macOS,
    the XDG data directory elsewhere.
    """
    local = os.environ.get("LOCALAPPDATA")
    if local:  # Windows
        return Path(local) / "redsquirrel"
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "redsquirrel"
    xdg = os.environ.get("XDG_DATA_HOME")
    return (Path(xdg) if xdg else Path.home() / ".local" / "share") / "redsquirrel"


_settings: Settings | None = None


def get_settings() -> Settings:
    global _settings
    if _settings is None:
        _settings = Settings.load()
        _settings.ensure_dirs()
        _settings.disable_third_party_telemetry()
    return _settings
