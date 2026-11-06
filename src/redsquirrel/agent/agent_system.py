"""Context-optimized multi-tier LangGraph supervisor DAG.

The planner never receives source. Deterministic Python resolves its symbol
targets and skeletonizes code before the worker sees it. Models execute
sequentially so the graph is predictable on a CPU-only workstation.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any, TypedDict

from redsquirrel.agent.nodes.apply_change import make_apply_change
from redsquirrel.agent.nodes.await_approval import make_await_approval
from redsquirrel.agent.nodes.finalize import make_finalize
from redsquirrel.agent.nodes.propose_change import MAX_REVISIONS, make_propose_change
from redsquirrel.agent.state import APPROVE, REVISE, AgentDeps, AgentState
from redsquirrel.logging import get_logger

log = get_logger(__name__)

MAX_CORRECTIONS = 2
"""Fallback only. The live bound is ``settings.agent_models.max_correction_attempts``;
this constant exists so the module can be imported and reasoned about without a
Settings object. Two constants that can disagree is one too many, so the verifier
reads the setting and falls back to this."""

SUPERVISOR_SYSTEM = (
    "You are a compact planning node. Return JSON only. Decompose the query into at most "
    "four sequential code-analysis subtasks. Identify C/C++ symbol names written in the "
    "query. You never receive or request source code. "
    "For each subtask set \"context\" to the kind of evidence it needs: "
    "\"symbols\" for a question about specific code; "
    "\"overview\" for what the repository is or how it is organised; "
    "\"build\" for how to build, run, test, configure or open it; "
    "\"docs\" for anything the documentation would answer; "
    "\"relations\" for who calls, uses or depends on a symbol, and what a change "
    "to it would affect. Schema: "
    '{"intent":"locate|explain|trace|modify|general","subtasks":'
    '[{"task":"...","target_symbols":["..."],"context":"symbols"}],"target_path":null}.'
)

CONTEXT_KINDS = ("symbols", "overview", "build", "docs", "relations")
"""What a subtask can ask retrieval for.

This field exists because the decision was previously made by regexes inside
the pruner, one layer too low. The pruner sees the planner's REWRITE of the
question ("Identify the main code file"), never the question, so it was
classifying a string that had already lost the thing being classified.

The planner's answer PROMOTES; it cannot demote. A subtask marked "symbols"
still gets the build path if the question reads as procedural, because a 1.5b
model returning a plausible-but-wrong field should cost extra context, never a
missing answer.
"""

SYNTHESIZER_SYSTEM = (
    "You combine verified code-analysis results into a concise UI payload. Return JSON only. "
    "Never add facts not present in the supplied results. Never refuse: if the results are "
    "thin, summarise exactly what they do contain and put what is missing in warnings. "
    "'Not applicable' is not an acceptable summary. Schema: "
    '{"summary":"...","sections":[{"title":"...","body":"...",'
    '"citations":[]}],"warnings":[]}.'
)


class Subtask(TypedDict, total=False):
    task: str
    target_symbols: list[str]
    context: str


class RefactoredAgentState(AgentState, total=False):
    raw_query: str
    subtasks: list[Subtask]
    evidence_request: dict[str, Any]
    evidence_rounds: int
    evidence_added: bool
    needs_evidence: bool
    current_subtask_index: int
    pruned_ast_context: dict[str, Any]
    active_code_output: str
    subtask_outputs: list[dict[str, Any]]
    correction_attempts: int
    error_log: list[str]
    final_payload: dict[str, Any]
    context_provenance: list[dict[str, Any]]
    degraded_reasons: list[str]
    verification_passed: bool
    verification_exhausted: bool


def _json_object(text: str) -> dict[str, Any] | None:
    candidate = text.strip()
    if candidate.startswith("```"):
        candidate = re.sub(
            r"^```(?:json)?\s*|\s*```$", "", candidate, flags=re.IGNORECASE
        )
    try:
        value = json.loads(candidate)
        return value if isinstance(value, dict) else None
    except json.JSONDecodeError:
        start, end = candidate.find("{"), candidate.rfind("}")
        if start < 0 or end <= start:
            return None
        try:
            value = json.loads(candidate[start:end + 1])
            return value if isinstance(value, dict) else None
        except json.JSONDecodeError:
            return None


def _fallback_plan(query: str) -> dict[str, Any]:
    from redsquirrel.agent.nodes.classify_intent import _heuristic

    symbols = re.findall(
        r"\b(?:[A-Za-z_]\w*::)+[A-Za-z_]\w*\b|\b[A-Z][a-z0-9]+(?:[A-Z][A-Za-z0-9]*)+\b",
        query,
    )
    intent = _heuristic(query) or "general"
    return {
        "intent": intent,
        "subtasks": [{
            "task": query,
            "target_symbols": list(dict.fromkeys(symbols))[:4],
            "context": _context_from_text(query),
        }],
        "target_path": None,
    }


def _context_from_text(query: str) -> str:
    """The deterministic reading of a question, used when the planner has none.

    Same patterns the pruner falls back to, applied here so a planner that
    returns no `context` field is no worse off than one that never existed.
    """
    from redsquirrel.retrieval.ast_pruner import (
        is_howto_query,
        is_overview_query,
        is_relations_query,
    )

    if is_relations_query(query):
        return "relations"
    if is_howto_query(query):
        return "build"
    if is_overview_query(query):
        return "overview"
    return "symbols"


def _unique(items: list[dict[str, Any]], *fields: str) -> list[dict[str, Any]]:
    """The same rows, first occurrence kept, compared on the fields that identify one.

    Every subtask accumulates onto the run's citation and provenance lists, and
    subtasks about one symbol retrieve overlapping slices by design - so the
    same excerpt arrives once per subtask that touched it. Undeduplicated, the
    chat panel renders the same chip four times and the user reads repetition as
    four separate pieces of evidence.

    `dict.fromkeys` is not enough: these are dicts, so they are unhashable, and
    two rows for the same span can differ in fields that do not identify it.
    """
    seen: set[tuple[Any, ...]] = set()
    out: list[dict[str, Any]] = []
    for item in items:
        key = tuple(item.get(f) for f in fields)
        if key not in seen:
            seen.add(key)
            out.append(item)
    return out


def make_supervisor(deps: AgentDeps):  # type: ignore[no-untyped-def]
    def supervisor(state: RefactoredAgentState) -> dict[str, Any]:
        query = state.get("raw_query") or state.get("question", "")
        completion = deps.models.supervisor.generate(
            f"USER QUERY:\n{query}",
            system=SUPERVISOR_SYSTEM,
            num_predict=getattr(deps.settings.agent_models, "supervisor_num_predict", 192),
            cancel=getattr(deps, "cancel_token", None),
        )
        plan = _json_object(completion.text) or _fallback_plan(query)
        from redsquirrel.agent.nodes.classify_intent import _heuristic

        deterministic_intent = _heuristic(query)
        if deterministic_intent is not None:
            plan["intent"] = deterministic_intent
        subtasks = plan.get("subtasks") if isinstance(plan.get("subtasks"), list) else []
        clean: list[Subtask] = []
        for item in subtasks:
            if not isinstance(item, dict) or not str(item.get("task", "")).strip():
                continue
            kind = str(item.get("context", "")).strip().lower()
            candidate: Subtask = {
                "task": str(item["task"]).strip(),
                "target_symbols": [str(s) for s in item.get("target_symbols", [])[:6]],
                "context": kind if kind in CONTEXT_KINDS else _context_from_text(query),
            }
            key = tuple(sorted(s.casefold() for s in candidate["target_symbols"]))
            twin = next(
                (
                    existing for existing in clean
                    if key
                    and tuple(sorted(s.casefold() for s in existing["target_symbols"])) == key
                ),
                None,
            )
            if twin is not None:
                twin["task"] += "\nAlso: " + candidate["task"]
            elif not any(
                existing["task"].casefold() == candidate["task"].casefold() for existing in clean
            ):
                clean.append(candidate)
        cap = 1 if deps.settings.agent_models.low_ram_mode else deps.settings.agent_models.max_subtasks
        clean = clean[:cap]
        if not clean:
            clean = _fallback_plan(query)["subtasks"]
        return {
            "raw_query": query,
            "intent": plan.get("intent", "general"),
            "subtasks": clean,
            "current_subtask_index": 0,
            "subtask_outputs": [],
            "correction_attempts": 0,
            "error_log": [],
            "evidence_request": {},
            "evidence_rounds": 0,
            "evidence_added": True,
            "target_path": plan.get("target_path") or state.get("target_path", ""),
            "change_instruction": query,
        }

    return supervisor


def make_ast_pruner(deps: AgentDeps):  # type: ignore[no-untyped-def]
    def ast_pruner(state: RefactoredAgentState) -> dict[str, Any]:
        index = state.get("current_subtask_index", 0)
        subtasks = state.get("subtasks", [])
        if index >= len(subtasks):
            return {"pruned_ast_context": {}}
        subtask = subtasks[index]
        request = state.get("evidence_request") or {}
        wants_relations = [str(name) for name in request.get("relations", [])][:3]
        requested = [
            *subtask.get("target_symbols", []),
            *[str(name) for name in request.get("symbols", [])][:4],
            *wants_relations,
        ]
        pinned = [
            *state.get("pinned_paths", []),
            *[str(path) for path in request.get("paths", [])][:3],
        ]
        query_text = subtask.get("task", "")
        if request.get("query"):
            query_text = f"{query_text} {request['query']}".strip()

        previous = str(state.get("pruned_ast_context", {}).get("text", ""))
        context = deps.ast_pruner.prune(
            repo_id=state["repo_id"],
            root=Path(state["repo_root"]),
            query=query_text,
            requested_symbols=list(dict.fromkeys(requested)),
            pinned_paths=list(dict.fromkeys(pinned)),
            original_query=state.get("raw_query") or state.get("question", ""),
            # A request for callers overrides the planned kind for this pass:
            # the worker has read the context and concluded the question is
            # about relationships, which is later and better information than
            # the plan had.
            context_kind="relations" if wants_relations else str(subtask.get("context", "")),
        ).to_state()
        added = bool(request) and context.get("text", "") != previous
        chunks = []
        if context.get("text"):
            first = (context.get("citations") or [{}])[0]
            chunks.append({
                "rel_path": first.get("rel_path", "retrieved-context"),
                "start_line": first.get("start_line", 1),
                "end_line": first.get("end_line", 1),
                "text": context["text"],
                "source": "lexical",
                "score": 1.0,
                "symbol_name": first.get("symbol_name"),
            })
        compatibility = {
            "chunks": chunks,
            "facts": [],
            "citations": [
                {**cite, "source": "lexical"} for cite in context.get("citations", [])
            ],
            "token_estimate": context.get("token_estimate", 0),
            "token_budget": deps.settings.agent_models.worker.num_ctx,
            "dropped_chunks": len(context.get("degraded_reasons", [])),
        }
        return {
            "pruned_ast_context": context,
            "evidence_request": {},
            "needs_evidence": False,
            "evidence_added": added if request else True,
            "context": compatibility,
            "citations": _unique(
                [*state.get("citations", []), *compatibility["citations"]],
                "rel_path", "start_line", "end_line", "symbol_name",
            ),
            "context_provenance": _unique(
                [*state.get("context_provenance", []), *context.get("provenance", [])],
                "rel_path", "start_line", "end_line", "symbol_name", "source",
            ),
            "degraded_reasons": list(dict.fromkeys([
                *state.get("degraded_reasons", []), *context.get("degraded_reasons", [])
            ])),
        }

    return ast_pruner


def make_worker(deps: AgentDeps):  # type: ignore[no-untyped-def]
    static_system = deps.coding_guidelines

    def worker(state: RefactoredAgentState) -> dict[str, Any]:
        index = state.get("current_subtask_index", 0)
        subtask = state.get("subtasks", [])[index]
        correction = ""
        if state.get("correction_attempts", 0):
            correction = (
                "\nCORRECTION REQUIRED:\n" + (state.get("error_log") or ["invalid output"])[-1]
            )
        context_text = state.get("pruned_ast_context", {}).get("text", "")

        howto = "## Commands documented in this repository" in context_text
        procedure = (
            "\nThis is a procedural question. Answer with the concrete steps in order, "
            "each as a command line the user can paste, copied exactly from the context. "
            "Do not tell the user to open or read a file; if a step is missing from the "
            "context, say which step is missing in uncertainties.\n"
            if howto else ""
        )

        rounds = state.get("evidence_rounds", 0)
        if rounds:
            asking = (
                "\nYou already requested more evidence once; what could be found "
                "has been added above. Answer from what is now present, and put "
                "anything still missing in uncertainties rather than asking again.\n"
            )
        else:
            asking = (
                "\nIf the context does not contain what the subtask needs, set "
                '"evidence_request" to the specific missing evidence - '
                '{"symbols":["Ns::Type::method"],"paths":["docs/build.md"],'
                '"relations":["Ns::Type::method"],'
                '"query":"words to search the documentation for"} - where '
                '"relations" asks the index who calls or depends on a symbol, '
                "which reading its body cannot tell you - and still "
                "answer with whatever the current context does support. Omit the "
                "field when the context is sufficient. Never request a whole "
                "directory or the entire repository.\n"
            )

        prompt = (
            "Return JSON only with schema "
            '{"answer":"...","citations":[{"rel_path":"...","line":1}],'
            '"uncertainties":[],"evidence_request":{}}.'
            f"{procedure}{asking}"
            f"\nSUBTASK:\n{subtask.get('task', '')}"
            f"\nPRUNED AST CONTEXT:\n{context_text}"
            f"\n{correction}"
        )
        completion = deps.models.worker.generate(
            prompt,
            system=static_system,
            num_predict=getattr(deps.settings.agent_models, "worker_num_predict", 512),
            cancel=getattr(deps, "cancel_token", None),
        )
        return {"active_code_output": completion.text.strip()}

    return worker


def _evidence_request(parsed: dict[str, Any] | None) -> dict[str, Any]:
    """The worker's request for more evidence, normalised and bounded.

    Bounded here rather than trusted: a request is model output, and this one is
    fed straight back into retrieval. Lists are capped, entries are strings, and
    an empty result means "no request" so a model that emits an empty object
    does not cost a round.
    """
    raw = (parsed or {}).get("evidence_request")
    if not isinstance(raw, dict):
        return {}
    symbols = [str(v).strip() for v in raw.get("symbols", [])[:4] if str(v).strip()]
    relations = [str(v).strip() for v in raw.get("relations", [])[:3] if str(v).strip()]
    paths = [str(v).strip() for v in raw.get("paths", [])[:3] if str(v).strip()]
    query = str(raw.get("query", "")).strip()[:120]
    request: dict[str, Any] = {}
    if symbols:
        request["symbols"] = symbols
    if relations:
        request["relations"] = relations
    if paths:
        request["paths"] = paths
    if query:
        request["query"] = query
    return request


# Identifier shapes an answer uses when it is talking about code: qualified
# names, camelCase, PascalCase, and anything written as a call.
_CODE_NAME = re.compile(
    r"(?:[A-Za-z_]\w*::)+[A-Za-z_]\w*|"
    r"\b[a-z_]\w*[A-Z][A-Za-z0-9_]*\b|"
    r"\b[A-Z][a-z0-9]+(?:[A-Z][A-Za-z0-9_]*)+\b|"
    r"\b[A-Za-z_]\w*(?=\(\))",
)

_DESCRIBES_A_CHANGE = re.compile(
    r"\b(?:code|snippet|implementation)\s+"
    r"(?:modifies|changes|replaces|adds|removes)\b",
    flags=re.IGNORECASE,
)


def _grounding_warnings(answer: str, context_text: str, intent: str) -> list[str]:
    """Two ways an answer drifts from the evidence it was given, as warnings.

    An identifier the answer names that appears nowhere in the pruned context
    was not read - it was recalled, or invented. And an analysis run that
    describes its excerpt as a change it made has confused reading the code with
    editing it, which is the one confusion this tool cannot afford.

    Both are reported, neither rejects the answer. The verifier already learned
    that lesson with stray citations (see `make_verifier`): rejection spends the
    correction budget and hands the user an empty answer whose `uncertainties`
    are internal commentary. The regex is also deliberately broad, so it will
    sometimes name an ordinary word - a false warning costs a line in the
    uncertainties list, a false rejection costs the answer.
    """
    out: list[str] = []
    unsupported = sorted(n for n in set(_CODE_NAME.findall(answer)) if n not in context_text)
    if unsupported:
        out.append(
            "names code identifiers absent from the retrieved context: "
            + ", ".join(unsupported[:6])
        )
    if intent != "modify" and _DESCRIBES_A_CHANGE.search(answer):
        out.append("describes an analysis excerpt as if it were a change to your code")
    return out


def make_verifier(deps: AgentDeps):  # type: ignore[no-untyped-def]
    limit = getattr(
        getattr(getattr(deps, "settings", None), "agent_models", None),
        "max_correction_attempts", MAX_CORRECTIONS,
    )
    evidence_limit = getattr(
        getattr(getattr(deps, "settings", None), "agent_models", None),
        "max_evidence_rounds", 2,
    )

    def verifier(state: RefactoredAgentState) -> dict[str, Any]:
        parsed = _json_object(state.get("active_code_output", ""))
        errors: list[str] = []
        if not parsed or not str(parsed.get("answer", "")).strip():
            errors.append("Worker must return valid JSON with a non-empty answer.")
        # A citation outside the context is a WARNING, not a rejection.
        #
        # Rejecting cost two correction attempts and then emitted an empty
        # answer whose `uncertainties` became the user's reply - so a question
        # about building a project came back as commentary about the pipeline
        # ("the Worker cited a file outside the pruned context"), which is true,
        # internal, and useless. An over-cited answer is worth far more than no
        # answer, and the citation is visibly attached for anyone checking.
        #
        # It also mis-fired by construction: profile-derived context is attributed
        # to "(build files)" and "(repository index)" rather than to a rel_path,
        # so a worker correctly citing CMakeLists.txt was rejected for citing the
        # very file it had been shown.
        context = state.get("pruned_ast_context", {})
        allowed = {
            str(c.get("rel_path"))
            for c in context.get("citations", []) + context.get("provenance", [])
            if c.get("rel_path")
        }
        stray = [
            str(cite.get("rel_path"))
            for cite in (parsed or {}).get("citations", [])
            if isinstance(cite, dict) and cite.get("rel_path") not in allowed
        ]
        warnings = (
            [f"cited outside the retrieved context: {', '.join(sorted(set(stray))[:3])}"]
            if stray else []
        )
        if parsed:
            warnings += _grounding_warnings(
                str(parsed.get("answer", "")),
                str(context.get("text", "")),
                str(state.get("intent", "general")),
            )
        if errors:
            attempts = state.get("correction_attempts", 0) + 1
            if attempts > limit:
                # Keep whatever the worker did produce. An exhausted subtask with
                # an empty answer erases the work and leaves the synthesiser
                # nothing but the failure to report.
                salvage = (parsed or {}).get("answer", "")
                exhausted = {
                    "subtask": state.get("subtasks", [])[state.get("current_subtask_index", 0)],
                    "answer": str(salvage).strip(),
                    "citations": (parsed or {}).get("citations", []),
                    "uncertainties": [
                        f"verification failed after {limit} correction attempt(s)"
                    ],
                    "attempts": attempts,
                }
                return {
                    "subtask_outputs": [*state.get("subtask_outputs", []), exhausted],
                    "current_subtask_index": state.get("current_subtask_index", 0) + 1,
                    "correction_attempts": 0,
                    "evidence_request": {},
                    "evidence_rounds": 0,
                    "evidence_added": True,
                    "needs_evidence": False,
                    "error_log": [*state.get("error_log", []), *errors],
                    "verification_passed": False,
                    "verification_exhausted": True,
                }
            return {
                "correction_attempts": attempts,
                "error_log": [*state.get("error_log", []), *errors],
                "needs_evidence": False,
                "verification_passed": False,
                "verification_exhausted": False,
            }

        # A worker that answered AND asked for more gets one more pass, unless
        # the previous pass added nothing - which is the signal that what it is
        # asking for is not in this repository, and asking again cannot help.
        request = _evidence_request(parsed)
        rounds = state.get("evidence_rounds", 0)
        if request and rounds < evidence_limit and state.get("evidence_added", True):
            return {
                "evidence_request": request,
                "evidence_rounds": rounds + 1,
                "needs_evidence": True,
                "verification_passed": False,
                "verification_exhausted": False,
            }

        unmet: list[str] = []
        if request:
            wanted = ", ".join(
                [*request.get("symbols", []), *request.get("relations", []),
                 *request.get("paths", [])][:3]
            ) or request.get("query", "more context")
            # Why the request went unmet is the difference between "your
            # repository does not contain this" and "we ran out of rounds", and
            # only the first tells the user something about their code.
            unmet.append(
                f"requested evidence not found in this repository: {wanted}"
                if not state.get("evidence_added", True)
                else f"further evidence was requested but the round limit was "
                     f"reached: {wanted}"
            )

        output = {
            "subtask": state.get("subtasks", [])[state.get("current_subtask_index", 0)],
            "answer": parsed["answer"],
            "citations": parsed.get("citations", []),
            "uncertainties": [*parsed.get("uncertainties", []), *warnings, *unmet],
            "attempts": state.get("correction_attempts", 0),
            "evidence_rounds": rounds,
        }
        return {
            "subtask_outputs": [*state.get("subtask_outputs", []), output],
            "current_subtask_index": state.get("current_subtask_index", 0) + 1,
            "correction_attempts": 0,
            "evidence_request": {},
            "evidence_rounds": 0,
            "evidence_added": True,
            "needs_evidence": False,
            "verification_passed": True,
            "verification_exhausted": False,
        }

    return verifier


def route_after_verifier(state: RefactoredAgentState) -> str:
    # Back to retrieval for THIS subtask, not on to the next one: the index is
    # deliberately not advanced when evidence was requested.
    if state.get("needs_evidence"):
        return "ast_pruner"
    if not state.get("verification_passed") and not state.get("verification_exhausted"):
        return "worker"
    return (
        "ast_pruner"
        if state.get("current_subtask_index", 0) < len(state.get("subtasks", []))
        else "synthesizer"
    )


def make_synthesizer(deps: AgentDeps):  # type: ignore[no-untyped-def]
    def synthesizer(state: RefactoredAgentState) -> dict[str, Any]:
        compact = json.dumps(state.get("subtask_outputs", []), ensure_ascii=False)
        completion = deps.models.synthesizer.generate(
            f"VERIFIED RESULTS:\n{compact}", system=SYNTHESIZER_SYSTEM, num_predict=700,
            cancel=getattr(deps, "cancel_token", None)
        )
        payload = _json_object(completion.text)
        if not payload:
            payload = {
                "summary": "\n\n".join(
                    str(item.get("answer", "")) for item in state.get("subtask_outputs", [])
                    if item.get("answer")
                ),
                "sections": [],
                "warnings": state.get("error_log", []),
            }
        # The synthesiser composes; it does not get to withhold. A 3b model asked
        # to summarise thin results will sometimes answer "summary is not
        # applicable as per the provided data" - which discards work the worker
        # actually did and reads, to the user, as the whole system failing.
        #
        # So: if the worker produced substance and the summary did not carry it,
        # the worker's answers ARE the answer. Composition is a presentation
        # step, and a presentation step that loses the content has failed at its
        # own job.
        worker_text = "\n\n".join(
            str(item.get("answer", "")).strip()
            for item in state.get("subtask_outputs", [])
            if str(item.get("answer", "")).strip()
        )
        summary = str(payload.get("summary", "")).strip()
        if worker_text and len(summary) < max(48, len(worker_text) // 8):
            payload["summary"] = worker_text
            payload.setdefault("warnings", []).append(
                "composed from the analysis results directly; the summary step "
                "returned less than it was given"
            )

        payload["subtasks"] = state.get("subtask_outputs", [])
        payload["subtask_status"] = [
            {
                "task": str(item.get("subtask", {}).get("task", "")),
                "status": str(item.get("status", "verified")),
                "retries": int(item.get("retries", item.get("attempts", 0))),
            }
            for item in state.get("subtask_outputs", [])
        ]
        provenance = state.get("context_provenance", [])
        token_estimate = int(state.get("context_token_estimate", 0))
        payload["context"] = {
            "provenance": provenance,
            "degraded_reasons": state.get("degraded_reasons", []),
            "token_estimate": token_estimate,
            "statistics": {
                "token_estimate": token_estimate,
                "automatic_items": sum(
                    str(item.get("source", "")).startswith("automatic")
                    for item in provenance
                ),
                "pinned_items": sum(
                    item.get("source") == "pinned" for item in provenance
                ),
            },
        }
        answer = str(payload.get("summary", "")).strip()
        if not answer:
            answer = "Analysis completed; see the structured result sections."
        return {"final_payload": payload, "answer": answer}

    return synthesizer


def _route_after_synthesizer(state: RefactoredAgentState) -> str:
    return "propose_change" if state.get("intent") == "modify" else "end"


def _route_after_propose(state: RefactoredAgentState) -> str:
    return "await_approval" if not state.get("error") and state.get("proposal_id") else "finalize"


def _route_after_approval(state: RefactoredAgentState) -> str:
    if state.get("decision") == APPROVE:
        return "apply_change"
    if state.get("decision") == REVISE and state.get("revision_count", 0) < MAX_REVISIONS:
        return "propose_change"
    return "finalize"


def _stage_detail(node: str, state: RefactoredAgentState) -> str:
    """What this pass is about, in the user's terms.

    Read from the state the node is ABOUT to run on, so the line appears before
    the work rather than after it - which is the whole point of a progress line.
    """
    subtasks = state.get("subtasks") or []
    index = state.get("current_subtask_index", 0)
    position = f"{min(index + 1, len(subtasks))} of {len(subtasks)}" if subtasks else ""
    current = subtasks[index] if 0 <= index < len(subtasks) else {}
    task = str(current.get("task", "")).strip()
    if len(task) > 72:
        task = task[:69].rstrip() + "..."
    symbols = ", ".join(current.get("target_symbols", [])[:2])

    if node == "ast_pruner":
        request = state.get("evidence_request") or {}
        if request:
            wanted = ", ".join([*request.get("symbols", []),
                                *request.get("relations", []),
                                *request.get("paths", [])][:2])
            return f"{position}: fetching {wanted or request.get('query', 'more evidence')}"
        return f"{position}: {symbols}" if symbols else position
    if node == "worker":
        attempt = state.get("correction_attempts", 0)
        suffix = f" (correction {attempt})" if attempt else ""
        return (f"{position}: {task}{suffix}" if position else task + suffix)
    if node == "verifier":
        return position
    if node == "synthesizer":
        done = len(state.get("subtask_outputs") or [])
        return f"{done} result(s)"
    return ""


def _staged(name: str, fn: Any, deps: AgentDeps) -> Any:
    from redsquirrel.agent.events import stage_event

    def wrapped(state: RefactoredAgentState) -> Any:
        if deps.emit:
            deps.emit(stage_event(name, _stage_detail(name, state)))
        return fn(state)

    return wrapped


def build_refactored_agent_graph(deps: AgentDeps, apply_service: Any, checkpointer: Any) -> Any:
    """The supervisor workflow, wired explicitly. Read top to bottom, this is the run."""
    from redsquirrel.agent.runner import END, StateMachine

    machine = StateMachine(start="supervisor", checkpoints=checkpointer)
    nodes = {
        "supervisor": make_supervisor(deps),
        "ast_pruner": make_ast_pruner(deps),
        "worker": make_worker(deps),
        "verifier": make_verifier(deps),
        "synthesizer": make_synthesizer(deps),
        "propose_change": make_propose_change(deps),
        "await_approval": make_await_approval(deps),
        "apply_change": make_apply_change(deps, apply_service),
        "finalize": make_finalize(deps),
    }
    for name, fn in nodes.items():
        machine.node(name, _staged(name, fn, deps))

    machine.edge("supervisor", "ast_pruner")
    machine.edge("ast_pruner", "worker")
    machine.edge("worker", "verifier")
    machine.route("verifier", route_after_verifier,
                  {"worker": "worker", "ast_pruner": "ast_pruner", "synthesizer": "synthesizer"})
    machine.route("synthesizer", _route_after_synthesizer,
                  {"propose_change": "propose_change", "end": END})
    machine.route("propose_change", _route_after_propose,
                  {"await_approval": "await_approval", "finalize": "finalize"})
    machine.route("await_approval", _route_after_approval,
                  {"apply_change": "apply_change", "propose_change": "propose_change",
                   "finalize": "finalize"})
    machine.edge("apply_change", END)
    machine.edge("finalize", END)
    return machine.validate()
