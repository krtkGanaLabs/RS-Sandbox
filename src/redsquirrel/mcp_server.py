"""RedSquirrel's code tools for outside agents (Claude Desktop, Claude Code, ...) over MCP.

A small JSON-RPC loop on stdin/stdout with no extra dependency. It offers the
same read tools the built-in agent uses; ``allow_proposals`` adds
``propose_change``, which only stores a draft for a person to review in
RedSquirrel. Nothing here writes to the repository.
"""

from __future__ import annotations

import json
import sys
from typing import Any, TextIO

from redsquirrel.services.core import CairnCore

SUPPORTED_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
INSTRUCTIONS = (
    "Tools over an indexed C++ repository: search symbols and text, read files and outlines, "
    "follow callers, callees, class hierarchies and includes, and see the repository overview. "
    "Prefer repo_overview first, then narrow down."
)


def _error(request_id: Any, code: int, message: str) -> dict[str, Any]:
    return {"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}}


def _result(request_id: Any, result: dict[str, Any]) -> dict[str, Any]:
    return {"jsonrpc": "2.0", "id": request_id, "result": result}


def handle(core: Any, repo_id: str, allow_proposals: bool, message: dict[str, Any]) -> dict[str, Any] | None:
    """The reply to one message; ``None`` for notifications."""
    request_id = message.get("id")
    method = message.get("method")
    params = message.get("params") or {}
    if request_id is None:
        return None
    if method == "initialize":
        asked = params.get("protocolVersion")
        return _result(request_id, {
            "protocolVersion": asked if asked in SUPPORTED_VERSIONS else SUPPORTED_VERSIONS[0],
            "capabilities": {"tools": {"listChanged": False}},
            "serverInfo": {"name": "redsquirrel", "version": "0.1"},
            "instructions": INSTRUCTIONS,
        })
    if method == "ping":
        return _result(request_id, {})
    if method == "tools/list":
        return _result(request_id, {"tools": core.mcp_tools(allow_proposals)})
    if method == "tools/call":
        name = params.get("name")
        arguments = params.get("arguments") or {}
        if not isinstance(name, str) or not isinstance(arguments, dict):
            return _error(request_id, -32602, "tools/call needs a tool name and an arguments object")
        outcome = core.call_tool(repo_id, name, arguments, allow_proposals)
        return _result(request_id, {"content": [{"type": "text", "text": outcome["text"]}],
                                    "isError": bool(outcome["failed"])})
    return _error(request_id, -32601, f"method not found: {method}")


def serve(core: Any, repo_id: str, allow_proposals: bool = False,
          incoming: TextIO | None = None, outgoing: TextIO | None = None) -> None:
    """Answer messages until stdin closes. Stray prints go to stderr, so stdout stays protocol only."""
    incoming = incoming or sys.stdin
    outgoing = outgoing or sys.stdout
    saved_stdout = sys.stdout
    sys.stdout = sys.stderr
    try:
        for line in incoming:
            line = line.strip()
            if not line:
                continue
            try:
                message = json.loads(line)
                reply = handle(core, repo_id, allow_proposals, message) if isinstance(message, dict) \
                    else _error(None, -32600, "a request must be a JSON object")
            except json.JSONDecodeError:
                reply = _error(None, -32700, "parse error")
            except Exception as exc:  # noqa: BLE001 - one bad request must not end the session
                reply = _error(message.get("id") if isinstance(message, dict) else None, -32603, str(exc))
            if reply is not None:
                outgoing.write(json.dumps(reply, ensure_ascii=False) + "\n")
                outgoing.flush()
    finally:
        sys.stdout = saved_stdout


def main(repository: str, allow_proposals: bool = False) -> int:
    core = CairnCore()
    serve(core, core.resolve_repository(repository), allow_proposals)
    return 0
