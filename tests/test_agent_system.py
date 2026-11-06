from __future__ import annotations

import json
from pathlib import Path
from types import SimpleNamespace

from redsquirrel.agent.agent_system import (
    _route_after_approval,
    _route_after_propose,
    _route_after_synthesizer,
    make_supervisor,
    make_synthesizer,
    make_verifier,
    route_after_verifier,
)
from redsquirrel.agent.state import APPROVE, REJECT, REVISE
from redsquirrel.config import RetrievalSettings, Settings
from redsquirrel.domain.ids import FileId, RepoId, SymbolId
from redsquirrel.domain.models import Language, SourceFile, Symbol, SymbolKind
from redsquirrel.llm.model_registry import AgentModelRegistry
from redsquirrel.retrieval.ast_pruner import AstPruner
from redsquirrel.retrieval.graph_expand import Expansion


class _Completion:
    def __init__(self, text: str) -> None:
        self.text = text


class _Model:
    def __init__(self, response: dict) -> None:
        self.response = response
        self.prompts: list[str] = []

    def generate(self, prompt: str, **_options):
        self.prompts.append(prompt)
        return _Completion(json.dumps(self.response))


def test_model_tiers_have_required_cpu_contexts() -> None:
    tiers = Settings().agent_models
    assert tiers.supervisor.num_ctx == 1024
    assert tiers.worker.num_ctx == 4096
    assert tiers.synthesizer.num_ctx == 2048


def test_all_agent_roles_share_one_backend() -> None:
    backend = _Model({})
    registry = AgentModelRegistry.from_backend(backend)
    assert registry.supervisor is backend
    assert registry.worker is backend
    assert registry.synthesizer is backend


def test_supervisor_never_receives_history_source() -> None:
    supervisor = _Model({
        "intent": "explain",
        "subtasks": [{"task": "Explain SessionManager", "target_symbols": ["SessionManager"]}],
        "target_path": None,
    })
    deps = SimpleNamespace(
        models=SimpleNamespace(supervisor=supervisor),
        settings=Settings(),
    )
    result = make_supervisor(deps)({
        "raw_query": "Explain SessionManager",
        "history": [{"role": "assistant", "content": "SECRET_CPP_BODY"}],
    })
    assert result["subtasks"][0]["target_symbols"] == ["SessionManager"]
    assert "SECRET_CPP_BODY" not in supervisor.prompts[0]


def test_supervisor_merges_repeated_target_subtasks() -> None:
    supervisor = _Model({
        "intent": "explain",
        "subtasks": [
            {"task": "Explain it", "target_symbols": ["Worker::run"]},
            {"task": "Cite it", "target_symbols": ["Worker::run"]},
        ],
    })
    deps = SimpleNamespace(
        models=SimpleNamespace(supervisor=supervisor), settings=Settings(),
    )
    result = make_supervisor(deps)({"raw_query": "Explain Worker::run"})
    assert len(result["subtasks"]) == 1
    assert "Also: Cite it" in result["subtasks"][0]["task"]


def test_verifier_allows_two_corrections_then_advances() -> None:
    verify = make_verifier(SimpleNamespace())
    state = {
        "subtasks": [{"task": "x", "target_symbols": []}],
        "current_subtask_index": 0,
        "active_code_output": "not json",
        "pruned_ast_context": {"citations": []},
        "subtask_outputs": [],
        "error_log": [],
    }
    first = verify(state)
    assert first["correction_attempts"] == 1
    assert route_after_verifier({**state, **first}) == "worker"
    second = verify({**state, **first, "correction_attempts": 1})
    assert second["correction_attempts"] == 2
    assert route_after_verifier({**state, **second}) == "worker"
    third = verify({**state, **second, "correction_attempts": 2})
    assert third["verification_exhausted"] is True
    assert third["current_subtask_index"] == 1
    assert route_after_verifier({**state, **third}) == "synthesizer"


def test_verifier_rejects_identifier_absent_from_context() -> None:
    verify = make_verifier(SimpleNamespace())
    result = verify({
        "intent": "explain",
        "subtasks": [{"task": "Explain publish", "target_symbols": ["publish"]}],
        "current_subtask_index": 0,
        "active_code_output": json.dumps({
            "answer": "`publish()` calls `notifySubscribers()`.", "citations": [],
        }),
        "pruned_ast_context": {"text": "void publish() { events_.push_back(event); }",
                               "citations": []},
        "subtask_outputs": [],
        "error_log": [],
    })
    assert result["verification_passed"] is True
    assert "notifySubscribers" in result["subtask_outputs"][0]["uncertainties"][-1]


def test_refactored_modify_path_keeps_human_approval_gate() -> None:
    assert _route_after_synthesizer({"intent": "modify"}) == "propose_change"
    assert _route_after_synthesizer({"intent": "explain"}) == "end"
    assert _route_after_propose({"error": "no_code_block"}) == "finalize"
    assert _route_after_propose({"proposal_id": "p1"}) == "await_approval"
    assert _route_after_approval({"decision": APPROVE}) == "apply_change"
    assert _route_after_approval({"decision": REJECT}) == "finalize"
    assert _route_after_approval({"decision": REVISE, "revision_count": 1}) == "propose_change"


class _Files:
    def __init__(self, source_file: SourceFile) -> None:
        self.source_file = source_file

    def get(self, file_id):
        return self.source_file if file_id == self.source_file.id else None

    def get_by_path(self, _repo_id, rel_path):
        return self.source_file if rel_path == self.source_file.rel_path else None


class _Symbols:
    def __init__(self, symbol: Symbol) -> None:
        self.symbol = symbol

    def for_file(self, file_id):
        return [self.symbol] if file_id == self.symbol.file_id else []

    def by_qualified_name(self, _repo_id, name):
        return [self.symbol] if name == self.symbol.qualified_name else []


class _Search:
    def __init__(self, symbol: Symbol) -> None:
        self.symbol = symbol

    def exact_symbol(self, _repo_id, name):
        return [self.symbol] if name in (self.symbol.name, self.symbol.qualified_name) else []

    def symbols_matching(self, _repo_id, _query, limit=4):
        return [(self.symbol, 1.0)][:limit]


class _Expander:
    def around_symbols(self, _repo_id, _names):
        return Expansion()


def test_ast_pruner_keeps_target_body_with_line_citation(tmp_path: Path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    (root / "worker.cpp").write_text(
        "void helper();\nvoid Worker::run() {\n  helper();\n}\n", encoding="utf-8"
    )
    repo_id, file_id = RepoId("r"), FileId("f")
    source_file = SourceFile(
        id=file_id, repo_id=repo_id, rel_path="worker.cpp", language=Language.CPP,
        size_bytes=50, sha256="x", mtime_ns=1,
    )
    symbol = Symbol(
        id=SymbolId("s"), repo_id=repo_id, file_id=file_id, kind=SymbolKind.METHOD,
        name="run", qualified_name="Worker::run", start_line=2, end_line=4,
        signature="void Worker::run()",
    )
    pruner = AstPruner(
        _Files(source_file), _Symbols(symbol), _Search(symbol), _Expander(),
        RetrievalSettings(), lambda text: list(text.encode()),
    )
    result = pruner.prune(repo_id, root, "Explain Worker::run", ["Worker::run"])
    assert "helper();" in result.text
    assert result.citations[0]["rel_path"] == "worker.cpp"
    assert result.citations[0]["start_line"] == 2


def test_ast_pruner_marks_pinned_provenance(tmp_path: Path) -> None:
    root = tmp_path / "repo"
    root.mkdir()
    (root / "worker.cpp").write_text("void Worker::run() {}\n", encoding="utf-8")
    repo_id, file_id = RepoId("r"), FileId("f")
    source_file = SourceFile(
        id=file_id, repo_id=repo_id, rel_path="worker.cpp", language=Language.CPP,
        size_bytes=22, sha256="x", mtime_ns=1,
    )
    symbol = Symbol(
        id=SymbolId("s"), repo_id=repo_id, file_id=file_id, kind=SymbolKind.METHOD,
        name="run", qualified_name="Worker::run", start_line=1, end_line=1,
        signature="void Worker::run()",
    )
    pruner = AstPruner(
        _Files(source_file), _Symbols(symbol), _Search(symbol), _Expander(),
        RetrievalSettings(), lambda text: list(text.encode()),
    )
    result = pruner.prune(
        repo_id, root, "Explain Worker::run", ["Worker::run"], ["worker.cpp"]
    )
    assert result.provenance[0]["source"] == "pinned"


def test_synthesizer_enriches_ui_payload_deterministically() -> None:
    model = _Model({"summary": "Done", "sections": [], "warnings": []})
    synthesize = make_synthesizer(
        SimpleNamespace(models=SimpleNamespace(synthesizer=model))
    )
    result = synthesize({
        "subtask_outputs": [{
            "subtask": {"task": "Explain Worker", "target_symbols": ["Worker"]},
            "answer": "Done", "citations": [], "status": "verified", "retries": 1,
        }],
        "context_provenance": [
            {"rel_path": "auto.cpp", "source": "automatic_target"},
            {"rel_path": "focus.cpp", "source": "pinned"},
        ],
        "context_token_estimate": 321,
        "degraded_reasons": ["fallback used"],
        "error_log": [],
    })
    payload = result["final_payload"]
    assert payload["subtask_status"][0] == {
        "task": "Explain Worker", "status": "verified", "retries": 1,
    }
    assert payload["context"]["statistics"] == {
        "token_estimate": 321, "automatic_items": 1, "pinned_items": 1,
    }
