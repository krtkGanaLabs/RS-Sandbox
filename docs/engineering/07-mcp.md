# Using RedSquirrel's code tools from Claude Desktop or Claude Code (MCP)

RedSquirrel can serve the same code tools its own agent uses to any MCP client:
symbol and text search, file reading and outlines, callers, callees, class
hierarchies, includes and the repository overview. Answers come from the local
index, so the client sees the code base the way RedSquirrel does.

## Before you start

Open and index the repository in RedSquirrel once. The server refers to it by
its id or by its root folder.

## Claude Code

```powershell
claude mcp add redsquirrel -- redsquirrel mcp --repo D:\Code\APACE
```

## Claude Desktop

In `claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "redsquirrel": {
      "command": "redsquirrel",
      "args": ["mcp", "--repo", "D:\\Code\\APACE"]
    }
  }
}
```

If `redsquirrel` is not on the PATH, use the Python that has it installed:
`"command": "C:\\path\\to\\python.exe", "args": ["-m", "redsquirrel.cli", "mcp", "--repo", "..."]`.

## Proposing changes

By default the server only reads. With `--allow-proposals` it also offers
`propose_change`: the proposal is stored as a draft in the conversation
"Proposals from MCP" of that repository and waits there for a person to review,
approve or reject it in RedSquirrel. The server never writes to the repository.

## Notes

- The server speaks JSON-RPC over stdin/stdout and needs no extra package.
- Diagnostics go to stderr; stdout carries only protocol messages.
- One server serves one repository. Add a second entry for another one.
