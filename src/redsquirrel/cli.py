"""Command-line adapter over the transport-neutral CairnCore facade."""

from __future__ import annotations

import argparse
import json
import sys
import time
from typing import Any

from redsquirrel.services.core import CairnCore
from redsquirrel.services.dto import (
    AskRequest,
    GraphQueryRequest,
    IndexRequest,
    NewConversation,
    OpenRepoRequest,
    PinRequest,
    ResumeRequest,
    to_json,
)

RESET, DIM, RED, GREEN, CYAN, BOLD = (
    "\033[0m",
    "\033[2m",
    "\033[31m",
    "\033[32m",
    "\033[36m",
    "\033[1m",
)

DEMO_QUESTIONS = [
    "What does the Scheduler class do?",
    "What calls Logger::info?",
    "Where is RetryTask defined and what does it inherit from?",
    "How does the retry backoff work?",
]


def _resolve_repo(core: CairnCore, wanted: str | None):
    repositories = core.repositories()
    if not repositories:
        raise SystemExit("no repositories indexed - run `redsquirrel index <path>` first")
    if wanted:
        for repository in repositories:
            if repository.id == wanted or repository.name == wanted:
                return repository
        raise SystemExit(f"no repository matching {wanted!r}")
    return repositories[0]


def _colour(enabled: bool) -> dict[str, str]:
    if not enabled:
        return {key: "" for key in ("reset", "dim", "red", "green", "cyan", "bold")}
    return {
        "reset": RESET,
        "dim": DIM,
        "red": RED,
        "green": GREEN,
        "cyan": CYAN,
        "bold": BOLD,
    }


def _print_diff(unified: str, colours: dict[str, str]) -> None:
    for line in unified.splitlines():
        if line.startswith(("+++", "---")):
            print(f"{colours['dim']}{line}{colours['reset']}")
        elif line.startswith("@@"):
            print(f"{colours['cyan']}{line}{colours['reset']}")
        elif line.startswith("+"):
            print(f"{colours['green']}{line}{colours['reset']}")
        elif line.startswith("-"):
            print(f"{colours['red']}{line}{colours['reset']}")
        else:
            print(line)


def _print_answer(result: Any) -> None:
    if result.status == "awaiting_approval":
        interrupt = result.interrupt or {}
        print((interrupt.get("diff") or {}).get("unified", ""))
        print("\n[proposal awaiting approval; use `redsquirrel resume` to decide]")
        return
    print(result.answer)
    if result.citations:
        print("\nsources:")
        for citation in result.citations[:10]:
            span = (
                f":{citation.start_line}-{citation.end_line}"
                if citation.start_line
                else ""
            )
            print(f"  {citation.rel_path}{span}")
    print(
        "\nintent=%s  context=%d tokens  dropped=%d  trace=%s"
        % (
            result.intent,
            result.context_tokens,
            result.dropped_chunks,
            (result.trace_id or "")[:8],
        )
    )


def cmd_doctor(_args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        health = core.health()
        runtime = core.runtime_info()
        print(f"data dir : {runtime['data_dir']}")
        print(f"sqlite   : {'ok' if health.sqlite else 'FAILED'} ({runtime['db_path']})")
        print(
            f"model    : {'loaded' if health.model else 'NOT LOADED'} "
            f"({health.model_path}, n_ctx={health.n_ctx}, "
            f"gpu_layers={health.n_gpu_layers})"
        )
        if health.model_sha256:
            print(f"sha256   : {health.model_sha256}")
        if health.model_error:
            print(f"           {health.model_error}")
        print(f"graph    : {'ok' if health.graph else 'FAILED'} ({health.graph_backend})")
        if health.graph_error:
            print(f"           {health.graph_error}")
        print(f"parser   : ok ({health.parser_backend})")
        return 0 if health.model else 1
    finally:
        core.close()


def _wait_for_index(core: CairnCore, repo_id: str) -> dict[str, Any]:
    previous = None
    while True:
        status = core.index_status(repo_id)
        progress = status.get("progress") or {}
        if progress != previous:
            print(f"  {progress.get('stage', 'working')} {progress}")
            previous = progress
        if not status["running"]:
            return status
        time.sleep(0.1)


def cmd_index(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = core.open_repository(OpenRepoRequest(root_path=args.path, name=args.name))
        print(f"repository {repository.name} ({repository.id})")
        core.index(
            repository.id,
            IndexRequest(full=args.full, max_files=args.max_files),
        )
        status = _wait_for_index(core, repository.id)
        print(json.dumps(json.loads(to_json(core.repository(repository.id))), indent=2))
        run = status.get("run") or {}
        return 0 if run.get("status") != "failed" else 1
    finally:
        core.close()


def cmd_ask(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        conversation = core.new_conversation(
            NewConversation(repo_id=repository.id, title=args.question[:60])
        )
        for rel_path in args.pin:
            core.pin(conversation["id"], PinRequest(rel_path=rel_path))
        _print_answer(core.ask(conversation["id"], AskRequest(question=args.question)))
        return 0
    finally:
        core.close()


def cmd_retrieve(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        result = core.retrieve(
            repository.id, args.query, args.limit, include_graph=not args.no_graph
        )
        print(f"{len(result['hits'])} symbol match(es) for {args.query!r}\n")
        for hit in result["hits"]:
            print(
                f"  {hit['score']:6.2f}  {hit['kind']:<9} "
                f"{hit['qualified_name']}\n"
                f"          {hit['rel_path']}:{hit['start_line']}-{hit['end_line']}"
            )
        if result["graph_error"]:
            print(f"\ngraph unavailable ({result['graph_error']}); continuing without it")
        print(
            f"\ncontext: {result['chunks']} chunk(s), {result['fact_count']} fact(s), "
            f"{result['tokens']}/{result['token_budget']} tokens, "
            f"{result['dropped_chunks']} dropped"
        )
        if args.show_context:
            print("\n" + "=" * 72)
            print(result["context"])
        return 0
    finally:
        core.close()


def cmd_propose(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        result = core.propose_files(
            repository.id, [args.file, *args.also], args.instruction
        )
        if result["status"] == "too_large":
            print(
                f"Files use {result['tokens']} tokens, over the "
                f"{result['token_budget']} token budget."
            )
            return 1
        if result["status"] == "declined":
            print(result["answer"])
            return 1
        colours = _colour(sys.stdout.isatty() and not args.no_colour)
        for diff in result["diffs"]:
            _print_diff(diff["unified"], colours)
        apply = args.yes
        if not apply:
            print("\nApply this change? [y/N] ", end="")
            apply = input().strip().lower() == "y"
        if apply:
            applied = core.apply(result["id"], repository.id)
            print(f"Applied. Backup: {applied['backup_dir']}")
        else:
            core.reject(result["id"])
            print("Rejected. Nothing was written to disk.")
        return 0
    finally:
        core.close()


def cmd_calls(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        query = "call_hierarchy_out" if args.outgoing else "call_hierarchy_in"
        rows = core.run_graph_query(
            repository.id,
            GraphQueryRequest(
                name=query,
                params={
                    "qualified_name": args.symbol,
                    "limit": args.limit,
                    "min_confidence": args.min_confidence,
                },
            ),
        )
        if not rows:
            suggestions = core.symbol_suggestions(repository.id, args.symbol)
            print(f"No call edges recorded for {args.symbol!r}.")
            if suggestions:
                print("Did you mean:\n  " + "\n  ".join(suggestions))
            return 1 if suggestions else 0
        for row in rows:
            indent = "  " * int(row["distance"])
            print(
                f"{indent}{row['qualified_name']}\n"
                f"{indent}{row['rel_path']}:{row['start_line']}"
            )
        return 0
    finally:
        core.close()


def cmd_refs(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        result = core.references(repository.id, args.symbol, args.limit)
        print(
            f"{len(result['certain'])} certain, "
            f"{len(result['possible'])} possible reference(s)"
        )
        for label in ("certain", "possible"):
            if result[label]:
                print(f"\n{label}:")
            for row in result[label]:
                print(
                    f"  {row['rel_path']}:{row['line']} "
                    f"{row['kind']} in {row['enclosing'] or '(file scope)'}"
                )
        return 0 if result["certain"] or result["possible"] else 1
    finally:
        core.close()


def cmd_resume(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        conversation_id = args.conversation
        if not conversation_id:
            waiting = [
                conversation
                for conversation in core.conversations(repository.id)
                if core.pending(conversation["id"])
            ]
            if len(waiting) != 1:
                print(
                    "Expected exactly one pending conversation; "
                    "use --conversation to select one."
                )
                return 1
            conversation_id = waiting[0]["id"]
        interrupt = core.pending(conversation_id)
        if not interrupt:
            print(f"Conversation {conversation_id} is not awaiting a decision.")
            return 1
        if args.decision == "revise" and not args.note:
            print("revise requires --note")
            return 1
        result = core.resume(
            conversation_id,
            ResumeRequest(decision=args.decision, note=args.note),
        )
        _print_answer(result)
        return 0
    finally:
        core.close()


def cmd_profile(args: argparse.Namespace) -> int:
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.repo)
        profile = core.repository_profile(repository.id)
        print(json.dumps(profile, indent=2 if args.full else None))
        return 0 if profile["sections"] else 1
    finally:
        core.close()


def cmd_purge(args: argparse.Namespace) -> int:
    selected = {
        name
        for name in (
            "traces",
            "checkpoints",
            "proposals",
            "chats",
            "profile",
            "docs",
            "logs",
        )
        if args.all or getattr(args, name)
    }
    if not selected:
        print("Nothing selected.")
        return 1
    core = CairnCore()
    try:
        for description in core.purge(selected):
            print(f"Removed {description}")
        return 0
    finally:
        core.close()


def cmd_demo(args: argparse.Namespace) -> int:
    index_args = argparse.Namespace(
        path=args.path,
        name=args.name,
        full=True,
        max_files=None,
    )
    if cmd_index(index_args):
        return 1
    core = CairnCore()
    try:
        repository = _resolve_repo(core, args.name)
        conversation = core.new_conversation(
            NewConversation(repo_id=repository.id, title="demo")
        )
        for question in args.question or DEMO_QUESTIONS:
            print("\n" + "=" * 72)
            print(f"Q: {question}\n")
            _print_answer(
                core.ask(conversation["id"], AskRequest(question=question))
            )
        return 0
    finally:
        core.close()


def cmd_mcp(args: argparse.Namespace) -> int:
    from redsquirrel.mcp_server import main as serve_mcp

    return serve_mcp(args.repo, args.allow_proposals)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="redsquirrel", description="Local C++ code analysis")
    sub = parser.add_subparsers(dest="command", required=True)

    command = sub.add_parser("mcp", help="serve the code tools to Claude Desktop or Claude Code over MCP (stdio)")
    command.add_argument("--repo", required=True, help="repository id or its root folder (opened and indexed in RedSquirrel)")
    command.add_argument("--allow-proposals", action="store_true",
                         help="also offer propose_change; proposals wait for review in RedSquirrel")
    command.set_defaults(func=cmd_mcp)

    command = sub.add_parser("doctor", help="check the model, SQLite and parser")
    command.set_defaults(func=cmd_doctor)

    command = sub.add_parser("index", help="index a repository")
    command.add_argument("path")
    command.add_argument("--name")
    command.add_argument("--full", action="store_true")
    command.add_argument("--max-files", type=int)
    command.set_defaults(func=cmd_index)

    command = sub.add_parser("ask", help="ask a one-off question")
    command.add_argument("question")
    command.add_argument("--pin", action="append", default=[], metavar="PATH")
    command.add_argument("--repo")
    command.set_defaults(func=cmd_ask)

    command = sub.add_parser("retrieve", help="show the exact retrieved model context")
    command.add_argument("query")
    command.add_argument("--repo")
    command.add_argument("--limit", type=int, default=15)
    command.add_argument("--no-graph", action="store_true")
    command.add_argument("--show-context", action="store_true")
    command.set_defaults(func=cmd_retrieve)

    command = sub.add_parser("propose", help="propose, review and decide a change")
    command.add_argument("file")
    command.add_argument("instruction")
    command.add_argument("--also", action="append", default=[], metavar="PATH")
    command.add_argument("--repo")
    command.add_argument("--yes", action="store_true")
    command.add_argument("--no-colour", action="store_true")
    command.set_defaults(func=cmd_propose)

    command = sub.add_parser("calls", help="query call hierarchy")
    command.add_argument("symbol")
    command.add_argument("--repo")
    command.add_argument("--outgoing", action="store_true")
    command.add_argument("--limit", type=int, default=100)
    command.add_argument("--min-confidence", type=float, default=0.4)
    command.add_argument("--no-colour", action="store_true")
    command.set_defaults(func=cmd_calls)

    command = sub.add_parser("refs", help="list references to a symbol")
    command.add_argument("symbol")
    command.add_argument("--repo")
    command.add_argument("--limit", type=int, default=200)
    command.add_argument("--no-colour", action="store_true")
    command.set_defaults(func=cmd_refs)

    command = sub.add_parser("resume", help="decide a suspended change")
    command.add_argument("decision", choices=["approve", "reject", "revise"])
    command.add_argument("--conversation")
    command.add_argument("--note", default="")
    command.add_argument("--repo")
    command.add_argument("--no-colour", action="store_true")
    command.set_defaults(func=cmd_resume)

    command = sub.add_parser("profile", help="show repository profile")
    command.add_argument("--repo")
    command.add_argument("--full", action="store_true")
    command.add_argument("--no-colour", action="store_true")
    command.set_defaults(func=cmd_profile)

    command = sub.add_parser("purge", help="remove locally persisted data")
    command.add_argument("--all", action="store_true")
    for category in (
        "traces",
        "checkpoints",
        "proposals",
        "chats",
        "profile",
        "docs",
        "logs",
    ):
        command.add_argument(f"--{category}", action="store_true")
    command.set_defaults(func=cmd_purge)

    command = sub.add_parser("demo", help="index and interrogate a repository")
    command.add_argument("path")
    command.add_argument("--name")
    command.add_argument("--question", action="append")
    command.set_defaults(func=cmd_demo)

    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
