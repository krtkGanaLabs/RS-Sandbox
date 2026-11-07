"""The MCP loop: protocol replies, tool calls and errors, without a real core."""

from __future__ import annotations

import io
import json

from redsquirrel.mcp_server import handle, serve


class FakeCore:
    def __init__(self) -> None:
        self.calls: list[tuple[str, str, dict, bool]] = []

    def mcp_tools(self, allow_proposals: bool) -> list[dict]:
        tools = [{"name": "search_symbols", "description": "find", "inputSchema": {"type": "object"}}]
        if allow_proposals:
            tools.append({"name": "propose_change", "description": "draft", "inputSchema": {"type": "object"}})
        return tools

    def call_tool(self, repo_id: str, name: str, arguments: dict, allow_proposals: bool) -> dict:
        self.calls.append((repo_id, name, arguments, allow_proposals))
        if name == "boom":
            raise RuntimeError("database is locked")
        return {"text": f"{name} ok", "failed": name == "unknown"}


def _run(lines: list[str], allow_proposals: bool = False) -> tuple[list[dict], FakeCore]:
    core = FakeCore()
    out = io.StringIO()
    serve(core, "repo-1", allow_proposals, io.StringIO("\n".join(lines) + "\n"), out)
    return [json.loads(line) for line in out.getvalue().splitlines()], core


def test_initialize_lists_and_calls_tools() -> None:
    replies, core = _run([
        json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-03-26"}}),
        json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}),
        json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list"}),
        json.dumps({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                    "params": {"name": "search_symbols", "arguments": {"query": "Axis"}}}),
    ])
    assert [reply["id"] for reply in replies] == [1, 2, 3]       # the notification gets no reply
    assert replies[0]["result"]["protocolVersion"] == "2025-03-26"
    assert [tool["name"] for tool in replies[1]["result"]["tools"]] == ["search_symbols"]
    assert replies[2]["result"] == {"content": [{"type": "text", "text": "search_symbols ok"}], "isError": False}
    assert core.calls == [("repo-1", "search_symbols", {"query": "Axis"}, False)]


def test_proposals_only_when_allowed() -> None:
    replies, _ = _run([json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list"})], allow_proposals=True)
    assert "propose_change" in [tool["name"] for tool in replies[0]["result"]["tools"]]


def test_errors_are_replies_not_crashes() -> None:
    replies, _ = _run([
        "this is not json",
        json.dumps({"jsonrpc": "2.0", "id": 4, "method": "resources/list"}),
        json.dumps({"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "boom"}}),
        json.dumps({"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "unknown"}}),
        json.dumps({"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"arguments": {}}}),
        json.dumps({"jsonrpc": "2.0", "id": 8, "method": "ping"}),
    ])
    assert replies[0]["error"]["code"] == -32700
    assert replies[1]["error"]["code"] == -32601
    assert replies[2]["error"] == {"code": -32603, "message": "database is locked"}
    assert replies[3]["result"]["isError"] is True
    assert replies[4]["error"]["code"] == -32602
    assert replies[5] == {"jsonrpc": "2.0", "id": 8, "result": {}}


def test_unknown_protocol_version_gets_the_newest() -> None:
    reply = handle(FakeCore(), "r", False, {"id": 1, "method": "initialize", "params": {"protocolVersion": "1999-01-01"}})
    assert reply["result"]["protocolVersion"] == "2025-06-18"
